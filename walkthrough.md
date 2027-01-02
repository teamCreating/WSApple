# Walkthrough

## 2026-12-29 18:03:39 UTC+08:00 | P1-1 · 基线与只读路径重放

- 从已同步的 823c9b9 创建 perf/phase5a-p1 和独立工作树。P0 正在做第 211 轮，整机测试串行。保持 IPC、调度、苹果服务和数据卷不变。
- 增加第 209 轮日志到原生 Files 的只读重放，按卷、调用和路径统计重复率、线程周期和墙钟，编译及 727 份日志重放完成。限制与复现见 docs/phase5a-p1-firmware.md。
- 固件属性 71053 次累计 8.55 秒，重复 95.59%。单路径最高为 dyld 文件组布局和名称索引，分别 7.12、3.80 秒。先评估按启动会话共享不可变名称，继续实时打开并验证各个文件。累计量不等同于整机收益。

## 2026-12-29 18:14:37 UTC+08:00 | P1-1 · dyld 只读固件名称共享索引已完成

- 静态分析定位每个新宿主重复建立 4822 项名称树。使用启动内匿名只读映射，排序完成且核验通过后发布。原有文件、权限、签名、子缓存及别名检查继续执行，按根目录、文件身份、版本、名称字节和映射地址验证，不匹配时回退原解析器。
- 新增独立进程、并发、拒写、损坏、替换和同时间戳改写回归并纳入 iNT/build.ps1。单独语法检查的 Zig 驱动报 FileNotFound，改用完整 x64 宿主构建通过，保留既有 imeCaret、candidate 警告。24C69 系统检查、索引测试和 10 项客体启动及 exec 用例通过。
- 16 对交替实测索引和首次查询线程周期全部降低，配对中位比 0.317，热查询 0.862。首次发布 4.443 ms。见 docs/phase5a-p1-firmware.md 和 docs/phase5a-p1-index.csv。按本轮缩小的验收范围仅标记该收益，不计整机和普通路径收益。未运行整机冷启动。

## 2026-12-29 18:22:54 UTC+08:00 | P1-2 · 已完成 ARM64 SVC 参数读取优化

- 静态分析发现 Unicorn 的批量读取仍逐个分派。仅在 x64 已验证 SVC 的同步回调内，从原 CPU 槽位一次取调用号与参数，保留时钟空参、异常、预算及线程公平性。保留通用读取作为夹具对照。
- 三轮各 24 对固定工作量 AB/BA，五个带参数场景配对中位线程周期降低 22.1%–26.0%。时钟对照不认定稳定收益。测试接入 iNT/build.ps1，数据及限制见 docs/phase5a-p1-engine.md 和 docs/phase5a-p1-svc.csv。
- x64 引擎和宿主构建、24C69 固件检查、六组引擎回归及 10 项客体测试通过。保留既有 imeCaret 和 candidate 警告。按要求未跑整机冷启动，不将局部结果计为全引擎加速。

## 2026-12-29 18:29:19 UTC+08:00 | P1-3 · 普通 madvise 连续映射验证已完成

- 已有第 211 轮日志识别出 481,357 次 madvise，其中 468,021 次只涉及一页。静态核对 reserve 和 machChange 维护的 occupied 区间后，复用它验证非清零提示的完整覆盖。保留原有参数、清零、空洞及 dyld 逐页检查。
- 基线和候选均通过完整 native_memory 回归。补充部分解除映射、原址重建、不可访问页、跨页和清零失败原子性用例。16 对 AB/BA 的 1、9、2204 页线程周期配对中位比分别为 0.24111、0.07458、0.000552，三组各 16 对均改善。
- 只标记连续映射内普通提示的收益，未跑整机冷启动。复现与数据见 docs/phase5a-p1-memory.md 和 docs/phase5a-p1-advice.csv。

## 2026-12-29 18:34:18 UTC+08:00 | P1-4 · Darwin 系统调用单页拷贝优化已完成

- 静态核对 accessible 和页表删除逻辑，发现每次短拷贝都要重新查树。第 211 轮 195,141 次成功的非空 gettimeofday 输出中，170,296 次与同日志上次同页。复用当前进程已有的页表节点，每次核对页地址及实时权限，保留延迟加载和写入记账。
- 新增撤权、跨页、解除映射、同址重建、同槽地址冲突回归。两版完整 native_memory 均通过。16 对 AB/BA 中，同页时间查询、时间加计数器、getrlimit、sigprocmask 线程周期配对中位数分别下降 21.2%、30.3%、52.8%、50.2%。跨页对照无稳定变化。
- 仅计原生内存后端下系统调用路径，未跑整机冷启动。复现与原始数据见 docs/phase5a-p1-copies.md 和 docs/phase5a-p1-copies.csv。

## 2026-12-29 18:40:35 UTC+08:00 | P1-1 至 P1-4 复查及 Mach 权限遍历优化

- 复核四项代码和原有数据，保留固件内容验证、SVC 调用约定和实时页权限检查。下一项优先评估返回值寄存器写回。详见 docs/phase5a-p1-review.md。
- protectPages 对同一范围按顺序读取页表，避免逐页重新查树及复制 Page，保留两阶段验证和写回。两轮合计 48 对 AB/BA，9 页和 225 页重复请求线程周期分别降低约 67.6% 和 85.3%，权限切换对应约 4.5% 和 4.9%。原始数据见 docs/phase5a-p1-protect.csv。
- 两版 native_memory 完整测试、候选版 dyld 冷热页混合权限、既有固件索引和 SVC 测试均通过。未跑整机冷启动，不外推为全系统加速。

## 2026-12-29 18:50:18 UTC+08:00 | P1-2 · x64 SVC 返回值寄存器写回已完成

- 静态核对 Unicorn A64 的 CF 独立存储和寄存器写入逻辑。正常返回与等待恢复共用当前 CPU 的 X0、CF 和可选 X1 写回，避免 NZCV 读改写及通用批量分派。保留非 x64 原路径和原预算、调度语义。
- 新增上下文恢复与实际 SVC 循环测试。三轮 AB/BA 每场景 72 对，单值成功、错误、双值和混合返回的每次循环线程周期配对中位降幅分别为 22.7%、25.1%、25.8%、27.5%。详见 docs/phase5a-p1-engine.md 和 docs/phase5a-p1-svc-result.csv。
- 7 项引擎测试、x64 构建、24C69 固件检查、10 项客体测试通过。未测 Darwin 服务体及整机冷启动。

## 2026-12-29 19:01:45 UTC+08:00 | P1-1 · 共享名称索引接入校验优化已完成

- 按实时镜像表顺序检查地址，仅在同一映射范围内复用查树结果，保留完整排列及内容核对。第一版重复查询变慢，最终版对已验证同名同址的条目在二分命中时直接返回。
- 24C69 固件 16 组 AB/BA，最终接入及首次查询线程周期降低 7.45%，墙钟降低 7.52%。重复查询周期增加 0.77%，两种顺序方向不一致。首次发布和重复查询均不标记收益。数据和取舍见 docs/phase5a-p1-firmware.md。
- 全部 4822 个镜像名、映射边界、继承、并发、失效及回退测试通过。未跑整机冷启动。

## 2026-12-29 19:11:18 UTC+08:00 | P1-4 · gettimeofday 按需采样已完成

- 核对时钟实现后，仅在有对应输出时读取墙钟和计数器。保留两次采样及写回顺序、跨页错误和时间换算。两页节点复用实验导致单页回退，已撤回并保留回归测试。
- 24 对 AB/BA，仅 timeval 同页和跨页的线程周期分别降低 47.94% 和 32.55%，两项均 24 对更快。双输出无稳定改善。native_memory 完整测试通过，未跑整机冷启动。详见 docs/phase5a-p1-copies.md。

## 2026-12-29 19:14:52 UTC+08:00 | P1-3 · BSD mprotect 重复权限请求优化已完成

- 合并映射资格及最大权限校验，保留 ENOMEM 优先级。首版单页切换连续两轮回退，最终直接复用已验证的单页节点，保留后端保护和逻辑权限更新顺序。
- 48 对 AB/BA，1、9、225 页重复设置相同权限的线程周期分别降低 16.61%、39.46%、47.11%。实际切换未认定稳定加速。两版 native_memory 全套通过，未跑整机冷启动。实验记录和数据见 docs/phase5a-p1-memory.md。

## 2026-12-29 19:28:45 UTC+08:00 | P1-1 · 修复无窗口 init 未绑定固件索引

- 复查发现无窗口 init 在原接入点尚未创建子进程表。将索引绑定统一移到 Process::load 取得实际表之后，保留按需发布和早期工作进程回退，不修改调度或 IPC 核心。
- 新增四种加载路径验证。native_memory、loader_cache、firmware_index、模块依赖、x64 编译、24C69 --check-system 和 10 项客体启动及换像测试通过。未跑整机冷启动，不认定新的整机收益。

## 2026-12-29 19:34:13 UTC+08:00 | P1 · P0 合并预检与子进程句柄边界

- 将固件句柄拒绝条件及只读接收逻辑与 P0 的进程表唤醒句柄分开，仍拒绝应用子进程传入固件句柄。把本分支 P1 记录移到文件开头，避免与 P0 争用相同的追加位置，既有正文保持原样。
- 独立 P1 和临时合并 P0 493d9d4 的 x64 宿主均编译通过。两版分别通过 24C69 --check-system 和 10 项客体启动及换像测试。临时合并使用本地 P0 已构建的 IPC 组件，未修改或合并 P0 分支，未跑整机冷启动。

## 2026-12-29 19:35:17 UTC+08:00 | P1-5 · 统一配对复测与 P1 最终复查

- 新增 iNT/tests/p1_bench.py，串行复测 dyld、SVC、madvise、权限及短调用，检查 AB/BA 顺序、工作量和指令预算。首次发布单列。复算 36 个计量项的 824 对结果，6 种无效样本均拒绝。
- 共享索引接入周期降低 70.19%，带参数 SVC 回调降低 21.60%–26.17%，返回回调降低 21.24%–23.50%。原生后端相对 823c9b9 的同页 timeval 降低 59.33%，9 页重复 BSD 保护降低 72.86%。范围与未覆盖项见 docs/phase5a-p1-final.md。
- 合并预检与 P0 493d9d4 无冲突，临时快照关键文件及两边日志均已核对。未实际合并，未运行整机冷启动，不推算原生差距、整机收益或 Setup 时间。

---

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

## 2026-12-23T02:59:35.3573590+08:00 · Integrate 5A runtime with standalone iOS windows

Merged 3a0e6bc into f353b5e. Ported private boot roles, typed null replies, dead fences and read-only file leases to shared WSM sources. Verified virtual copy snapshot isolation separately from live file leases. Moved ordinary dispatch denial checks inside IPC. Preserved supervised tracing and standalone window paths.

LENOVO 21RK00A5CD, Core Ultra 5 225H (14C/14T), Windows 11 Pro x64 26300. Native host built, 49 collector tests, 34 shared IPC and 31 bridge tests passed. Real iPhone14,7 d27ap 24C69 window regression pending.

## 2026-12-23T03:05:31.6169582+08:00 · Sync RunningBoard application roles

Integrated eff201b and retained both experiment histories. Verified foreground identity correlation with 50 collector tests and role transitions with trust_ports on LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 26300. These checks use no guest firmware.

## 2026-12-23T03:16:45.3482128+08:00 · Bound parallel iOS subcache verification

Use up to four workers including the caller. Keep full hashes and consume results in manifest order even if a later member completes first. The caller drains remaining work if spawning fails.

LENOVO 21RK00A5CD, Core Ultra 5 225H (14C/14T), 33812254720 bytes RAM, Windows 11 Pro x64 26300. iPhone14,7 d27ap iOS 27.3 24C69, 87 caches. Release verify, warm workspace, order ABBAABBAAB. All ten commands succeeded with matching output. Times in seconds include CLI overhead. No app or display involved.

- A 5edd413 SHA-256 BDCABB3F6365F678F29E2F435CE7F7FF9C0608D83EEC66B28320A2B7C99DE4A9 — 3.4494573, 3.3382339, 3.5849864, 3.4840363, 3.602467
- B source blob 76ae36c SHA-256 42473B989C2CF12A91259CDAE4E510AA762AD79D0B6DCB412552386C931EEB9F — 1.6339697, 1.3233027, 1.4410143, 1.4340376, 1.3506722

Median fell 58.8%. The later test build had a different digest (8E876795 prefix). Release tests passed including 16 unit tests and two synthetic CLI scenarios. The external macOS data test was skipped.

## 2026-12-23 02:59:12 UTC+08:00 · iOS 5A · 补全 Darwin 角色与重置

eff201b 冷启动中 RunningBoard 为 SpringBoard 设置角色 4、为 PID 36 设置角色 3 时收到 EINVAL。按 XNU resource_private.h 的 PRIO_DARWIN_ROLE 定义接受 0 至 7，用 optional 区分查询和写入 0 重置，保留权限及 PID 复用检查。

独立 x64 宿主 iuwp-roles.exe 编译成功；重编并运行 trust_ports.exe 通过，覆盖全部角色、重置以及 8、UINT32_MAX 不改变旧值。正在运行的 eff201b 不含本次修复，尚未验证新宿主的画面。

## 2026-12-23 03:11:28 UTC+08:00 · iOS 5A · 当前任务 mach_vm_copy

eff201b 中 SpringBoard 和 Setup 分别发出 70 和 8 次 MIG 4807。补上当前任务的 56 字节请求解析，校验 NDR 和完整读写范围，以不超过 64 MiB 的快照处理重叠及别名。9b6e358 冷启动已确认角色 4、3 返回成功，该轮不含复制改动。

重编 ARM64 cacheprotect 并用 ld64.py 重链。旧宿主两项保护测试在新增复制检查处失败，独立 x64 宿主 iuwp-copy.exe 的 cache.py 64 项通过，包括重叠、非法地址、坏 NDR、长度上限、零长度及跨只读页不部分写入。尚未证明与主屏转场有关。

## 2026-12-23T03:29:21.7566876+08:00 · Sync Darwin roles and self-task memory copies

Integrated 15e291d and 9b6e358 into the shared iOS host. Preserved both sets of experiment notes. LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Rebuilt the x64 host, trust_ports and ARM64 cacheprotect. Role checks and both synthetic cache protection tests passed. The earlier offline Calculator, FileManager and routing shortcut checks used 9532dd2 on iPhone14,7 d27ap 24C69 at 390x844.

## 2026-12-23T03:42:19.1050724+08:00 — Verified iOS window reactivation

Host used for the current iOS experiments is LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest is iPhone14,7 (d27ap), iOS 27.3 build 24C69. These observations are not Windows 10 22H2 compatibility results.

The workspace now separates manifest and path validation from full dyld runtime verification. Full runtime verification still runs before every new launch. The window command can inspect an already installed app and an existing persistent app home without provisioning volumes, then ask the native presenter to restore the matching window. Temporary environments and missing homes continue through the normal verified launch path. Added a regression covering default and named isolated homes, missing home behavior, temporary refusal, and invalid bundle IDs.

Validation on this host passed the focused activation lookup unit test. The release build and real IPA routing, calculator, file manager, and network suites were run during the previous activation checkpoint on the same guest firmware. This patch has not yet repeated the real IPA suite. Measurements from the earlier firmware-verification benchmark only cover warm-cache dyld verification and do not establish full app startup or interaction latency.

## 2026-12-23T03:47:58.0516833+08:00 — Real IPA regression after activation optimization

Host LENOVO 21RK00A5CD (Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300). Guest iPhone14,7 board d27ap, iOS 27.3 build 24C69. This is not a Windows 10 compatibility run.

After commit ef3d56b, the real IPA suite passed for Calculator, FileManager, and 交路查询. The routing framework was verified and mapped, the Favorites view survived a same-PID same-HWND window restoration, Calculator state and isolated history checks passed, concurrent temporary windows reclaimed their own data, and FileManager cancel/save preserved UTF-8 content. A separate fresh temporary routing environment completed the live G2 query with populated rows and a successful trustd TLS verdict.

Evidence is under ignored .local/phase5b/activation-ef3d56b and .local/phase5b/network-ef3d56b. These runs establish functional coverage after the optimization. They do not yet provide repeated activation latency percentiles.

## 2026-12-23T03:59:13.1299872+08:00 — Repeated iOS window restoration benchmark

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Explicit guest label iPhone14,7 (d27ap), iOS 27.3 build 24C69. The Windows 10 22H2 target was not measured.

Added optional repeated restoration sampling to the real iOS window suite. The test starts a QPC timestamp immediately before Windows shell activation, then measures until the existing window is restored and the routing app Favorites content is observed. The report contains 30 raw samples, nearest-rank percentiles, host and guest labels, and SHA-256 values for the CLI, native host, IPA and test harness. The real IPA framework mapping and packaged file integrity checks also ran.

Final 30-sample result passed with P50 377.321 ms and P95 393.9901 ms. P95 meets the 500 ms target. P50 is 77.321 ms above the 300 ms target. One earlier 30-sample attempt timed out while checking restored app content. A five-sample diagnostic and the final 30-sample run passed. Keep the intermittent content timeout visible as a stability issue.

The full report is in ignored .local/phase5b/perf-release/activation-performance.json. Do not merge these values with the Windows 10 target or historical Xeon experiments.
## 2026-12-23T04:09:24+08:00 — Attribute IPC resume traces to completed waits

Ported upstream change 501c9898be4aa8c2cbc7a867278d0284e90b7529 from origin/codex/wsapple-modules into the WSApple source actually compiled by iNT/build.ps1. The resume trace is now emitted by the IPC wait completion callback, where the completed thread index and reply are known. This keeps an interleaved ready thread from being recorded as the waiter that resumed. The trace reports wait completion, not when the guest thread later receives CPU time.

On LENOVO 21RK00A5CD with Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, ./iNT/build.ps1 rebuilt the x64 host successfully. The compiler emitted four existing missing-field initializer warnings in iNT/src/darwin/ipc/mig.hpp. iNT/tests/test_phase5a.py passed all 50 tests. These checks used no guest firmware. The routing IPA is absent from the local workspace, so the real iPhone14,7 (d27ap), iOS 27.3 build 24C69 window regression was not repeated for this trace-only change. Prior real IPA evidence remains under .local/phase5b/perf-release and is not a result for this new binary.

## 2026-12-23T04:23:31+08:00 — Repeat iOS routing window restoration on the current host

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest label iPhone14,7 (d27ap), iOS 27.3 build 24C69. This is not a Windows 10 22H2 result.

Ran the current iNT x64 host against the real 交路查询 2.5.3 IPA from the Downloads folder using the existing release wsapple.exe and the Phase 5B Windows desktop harness. The suite wrapper could not start because Cargo was absent from this PowerShell session, so the harness was invoked directly with the existing release binary. The embedded EMURoutingTrackerFramework verified and mapped successfully. All 30 shortcut activations restored Favorites on the same PID 63248 and HWND 3676024.

Windows QueryPerformanceCounter measured shortcut process start through restored Favorites content observation. P50 was 360.9511 ms and P95 was 396.5857 ms. P50 improved by 16.3699 ms relative to the previous recorded run at 377.321 ms, while remaining 60.9511 ms above the 300 ms target. P95 remains below 500 ms. Raw samples and binary, IPA, harness and helper digests are in ignored `.local/phase5b/perf-d884b1f/activation-performance.json`. The fresh regression completed without changing tracked code.

## 2026-12-23T04:29:25.8215558+08:00 — Routing launch and measurement guide

Checked the IPA install, shortcut, console and regression entry points against the scripts. Clarified firmware verification on fresh launch and recorded the prior 30-run result for LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro 26300 and guest iPhone14,7 d27ap iOS 27.3 24C69. Documentation only.

## 2026-12-23T04:31:53.0922333+08:00 — Sync Home gesture tracking

Fetched origin. All commits on phase5b-ios are present. Applied the iNT changes from wsapple-modules 3492ec8 so digitizer events preserve the starting edge across the gesture. LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro 26300. Rebuilt x64 and passed io_digitizer and io_digitizer_event without guest firmware. SpringBoard transition remains unverified.

## 2026-12-23T04:33:35.6062459+08:00 — Separate shortcut restoration observations

Record QPC at first observed log, non-minimized window and validated content, before timing file readback. Include the actual shortcut target hash. Observations include polling delays. LENOVO 21RK00A5CD Core Ultra 5 225H Windows 11 Pro 26300, guest iPhone14,7 d27ap iOS 27.3 24C69. Five real routing restores under .local/phase5b/edge1 passed with median 374.75 ms. The log appeared at median 171.66 ms and the window at 348.21 ms.

## 2026-12-23T04:46:16.2532415+08:00 — Buffer shared workspace manifest reads

Use BufReader to avoid per-byte file reads in serde_json for both platforms. Keep native window ownership checks and full launch verification. Discarded the experimental direct Rust restore path after 30 samples at P50 354.5387 ms and P95 390.5993 ms in .local/phase5b/direct1. It duplicated native checks for little observed benefit.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Rebuilt release and ran integration/ios_windows.py directly. All 30 routing restores retained PID 22996 and HWND 15863454 with Favorites visible. Recomputed nearest-rank P50 219.7208 ms and P95 237.5856 ms from .local/phase5b/buffered1/activation-performance.json. Framework verification, executable mapping, file integrity, live G2 results and trustd verdict passed. Calculator isolation and cleanup, FileManager IME cancel and UTF-8 save passed. Rust release tests passed with 17 unit tests and one ignored external test. No Windows 10 or manual desktop checks.

## 2026-12-23T04:59:00.3335857+08:00 — Separate Windows and iOS model labels in Phase 5A reports

Added independent optional host and guest labels to the collector and both boot examples. Blank values fail before boot, omitted values remain null, and labels stay out of runtime arguments. All 53 collector tests passed, including three label regressions.

Earlier baseline d309ef8 on LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, 390x844@3, default clock, 64 processes, 225000 ms and 2500000000 instructions. A separate system copy with matching IPSW resources verified target images but produced no system-panel record. Boot stopped with budget-timeout (125), collector exit 1. AppleKeyStore was missing at startup log line 1230. Its role in the timeout is unknown. First frame, Home and interaction remain unverified. Original evidence preserved in .local/phase5a/21RK00A5CD-d27ap-24C69-d309ef8/default. The upstream f90e481 passcode screen was a separate run.

## 2026-12-23T05:15:21.8107328+08:00 — Sync AppleKeyStore discovery from ac57422

Preserve local IPC traces and report unsupported methods without assuming volume state. Rebuilt x64 (SHA-256 prefix 10128A42CAC996DE), 53 Phase 5A collector tests passed. Host LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro 26300. Guest iPhone14,7 d27ap iOS 27.3 24C69. Earlier default-clock runs d309ef8 and d3cf2da had identical runtime, bridge and sessiond hashes and pending SpringBoard 5b9175 and backboardd 5b8d92 sends without matching receive traces. They ended on timeout and instruction budget respectively, both without a verified panel.

On the new host Calculator isolation and FileManager cancel/save passed. Routing framework mapped, but two restore runs failed before G2. The second trace in .local/phase5b/21RK00A5CD-d27ap-24C69-ac57422-repeat.log shows a zero client dimension during capture. The first exception was truncated.

## 2026-12-23T05:18:48.5844182+08:00 — Wait for a drawable client during shortcut restoration

Keep the original 15 second restore deadline and verify ownership before reading client geometry. An empty client during restoration delays capture. Record client readiness on the same clock and fingerprint lifecycle.py. Content checks and total latency include this wait.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 26300. Guest iPhone14,7 (d27ap), iOS 27.3 24C69. Report .local/phase5b/21RK00A5CD-d27ap-24C69-9c19d7b-client. Routing 2.5.3 verified its framework, retained PID 60520 HWND 4329176 for all 30 Favorites restores and passed a fresh G2 query with TLS. P50 206.4606 ms passed. P95 695.9427 ms exceeded 500 ms. Four samples exceeded 500 ms. Three were already slow when IsIconic cleared and one spent another 532 ms after client readiness. Cause unresolved.

## 2026-12-23T05:24:53.2283524+08:00 — Profile Favorites readback and validation per restore

Record every attempt to distinguish slow frame capture and resizing from validation and retries. Retain full end-to-end QPC measurements. Host LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 26300. Guest iPhone14,7 (d27ap), iOS 27.3 24C69. Offline routing 2.5.3 retained PID 43096 and HWND 3148576 for 30 restores in .local/phase5b/21RK00A5CD-d27ap-24C69-c55f0b9-attempts. Each passed on first capture. Frame generation took at most 41.6682 ms and validation at most 2.8111 ms. Nearest-rank P50 202.2833 ms, P95 249.3301 ms, maximum 464.4171 ms. Only the harness digest changed since the preceding 695.9427 ms P95 run. The earlier outliers remain unexplained.

## 2026-12-23T05:37:26.6544569+08:00 — Report Phase 5B latency targets independently

Keep the original nearest ranks and raw samples. Print and store the inclusive per-percentile limits and outcomes while allowing the requested G2 test to finish. Three unit tests passed. Replayed the two prior 30-sample reports without modifying them. Both reproduced their original ranks, including the 695.9427 ms P95 miss and 249.3301 ms pass.

Host LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 24C69. Routing 2.5.3 verified and mapped its framework, retained PID 62932 and HWND 4591320 through one warmup and 30 measured restores, and passed live G2 with TLS. P50 205.4811 ms and P95 219.0073 ms met both targets. Evidence under .local/phase5b/21RK00A5CD-d27ap-24C69-a725bd3-targets. Earlier latency outliers remain unexplained.

Separate Phase 5A fresh volume on the same labeled machine and guest at 390x844@3, default clock, .local/phase5a/21RK00A5CD-d27ap-24C69-a725bd3/default. Target images verified. The launchd missing-service notice was absent, but AppleKeyStore selector 0 returned unsupported and direct keybagd exited 71. Budget timeout 125, no verified panel or Home interaction. No causal link established. Kept the discovery implementation and omitted the fixed device state from upstream c496c30.

## 2026-12-23T05:49:58.7078416+08:00 — Time native iOS window restoration requests

Recorded QPC before and after ShowWindowAsync and aligned both readings with the shell request. Older hosts yield nulls. The asynchronous return gives no guarantee that the window has painted. Preserved foreground activation and original ownership checks. Six activation tests passed, including malformed and legacy traces.

Host LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 26300. Guest iPhone14,7 (d27ap), iOS 27.3 24C69. Both Phase5B-iOS suite runs passed Calculator isolation and cleanup, FileManager cancel and UTF-8 save, routing framework mapping and live G2 with TLS. Under .local/phase5b/21RK00A5CD-d27ap-24C69-2710d48-suite the baseline P50 was 207.4139 ms and P95 714.4767 ms. Four slow samples each passed the first content check and were already slow before observing a restored window.

The sibling 2710d48-qpc run used rebuilt iNT SHA-256 prefix 45369edfbf65e18c with one existing initializer warning. PID 61388 and HWND 5443288 retained Favorites. All 30 native timing pairs were present. Request P50/P95 from shell invocation were 172.1583/181.707 ms, maximum API duration 0.062 ms. End-to-end P50/P95 were 214.9527/229.0161 ms. Earlier outliers remain unresolved.
## 2026-12-23T06:10:14.3867096+08:00 — Validate repeated Phase 5B routing restoration on the labeled host

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Do not read this as a Windows 10 22H2 measurement. The real routing-query IPA 2.5.3 (moe.railway.ios, SHA-256 e5dc293057355374421d3781c144c4b574aa2611221dc399631df5e125a89bc5) was measured offline through the existing shell shortcut and native window restore path. All 64 samples retained PID 63380 and HWND 10361000 and validated Favorites on the first content capture.

Nearest-rank end-to-end P50 was 205.0564 ms and P95 was 218.1958 ms, meeting the inclusive 300 ms and 500 ms targets. Native restore request observation P95 was 172.603 ms. The maximum synchronous ShowWindowAsync call duration was 0.1505 ms, so its return is not the completion signal. The maximum end-to-end sample was 233.1801 ms. No slow-tail sample comparable to earlier observations above 500 ms appeared. The intermittent tail cause remains unresolved.

The report, raw observations and binary fingerprints are preserved in ignored .local/phase5b/21RK00A5CD-d27ap-24C69-9682afd-64/activation-performance.json. This run measured restoration only. It did not repeat Calculator, FileManager or online G2 checks. The previous full suite result remains separately documented. The latest fetched wsapple-modules change c326d64 adds Poster/Wallpaper framework extraction paths for Phase 5A SpringBoard work and has no demonstrated benefit to Phase 5B routing or shared host behavior, so it was not cherry-picked. No commits were missing relative to origin/codex/phase5b-ios at this comparison.
## 2026-12-23T06:11:22.2143597+08:00 — Correct the Phase 5B evidence text and record branch review

Corrected a PowerShell escape control character in the previously added IPA SHA-256 so the evidence entry contains the exact digest e5dc293057355374421d3781c144c4b574aa2611221dc399631df5e125a89bc5. Reviewed fetched branch tips. origin/main is an ancestor of this branch and its opt-in iOS networking, real G2 query and guest trustd TLS checks are already included. origin/codex/phase5b-ios contributes no commits missing from this branch.

A shared-module candidate benefiting iOS and macOS is the Rust workspace manifest loader in src/workspace.rs, used by both window launch paths. The already-integrated BufReader change avoids per-byte reads while retaining the same validated schema and runtime path. Current Windows 11 iOS restoration evidence shows the gain for that path. There is no separate macOS comparative measurement in this pass, so the cross-platform benefit is a code-path assessment rather than a measured macOS result. The newly fetched c326d64 wallpaper/poster extraction paths belong to Phase 5A SpringBoard resources and do not apply to Phase 5B app window restoration.
## 2026-12-23T06:18:22.4804229+08:00 — Repeat full Phase 5B iOS application acceptance

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. This run used the x64 Windows 11 host and does not establish Windows 10 22H2 compatibility.

Ran the full real-window suite with Calculator, FileManager and routing-query IPA 2.5.3 (bundle moe.railway.ios). Calculator default and named environments retained independent history and identities. Two simultaneous temporary windows used separate identities and each released only its own data. FileManager cancel preserved the original file and save wrote Start中文测试 as UTF-8. The routing app verified and mapped EMURoutingTrackerFramework, preserved Favorites when its window was restored, and completed a live G2 query in a fresh temporary container with train and date rows. Evidence screenshots are under .local/phase5b/21RK00A5CD-d27ap-24C69-final-suite.

The x64 host SHA-256 was 45369edfbf65e18cfc5e086e97e16397afad362b76dccacb54508a34fa052d46, matching the previously recorded QPC-instrumented host. The launcher metric suite passed 26 tests, the iOS activation metric suite passed 6 tests, and the Phase 5A collector suite passed 53 tests. The live run exited successfully. It did not include a new repeated latency benchmark. The separate 64-sample offline benchmark remains the source for the 205.0564 ms P50 and 218.1958 ms P95 result.  Verified the corrected IPA digest in the earlier 64-sample entry as e5dc293057355374421d3781c144c4b574aa2611221dc399631df5e125a89bc5. Verified no ESC control character remains in this file.


## 2026-12-23T06:42:42.0340797+08:00 — Label Phase 5B experiment evidence

Added an explicit `-ExperimentGuestModel` label to ordinary real IPA acceptance runs. Activation runs retain their existing required-label behavior. The regression now writes `experiment.json` alongside screenshots with the UTC run time, host manufacturer and model, CPU, Windows caption and build, guest model label, and guest iOS version and build. Each PNG embeds the same host, guest and firmware values in text metadata. Pixel content is unchanged.

On LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Microsoft Windows 11 Pro build 26300, the labeled full real-window run used guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. The release host was rebuilt with Rust 1.100.1. All 17 wsapple tests and 26 IPA launcher tests passed. Calculator environment isolation and temporary cleanup passed, FileManager cancel and UTF-8 save passed, EMURoutingTracker framework verification and window restoration passed, and the live G2 query returned train and date rows with TLS trust verification. Experiment metadata and nine labeled captures are under ignored `.local/phase5b/21RK00A5CD-d27ap-24C69-labeled-rebuild`. Verified all nine PNG metadata blocks against `experiment.json`. Windows 10 22H2 remains unverified.

## 2026-12-23T06:58:53.2715300+08:00 — Revalidate Phase 5B branch and focused release checks

Host identification from Win32_ComputerSystem and Win32_OperatingSystem is LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Microsoft Windows 11 Pro version 10.0.26300, x64, with 31.49 GiB RAM. This host does not provide Windows 10 22H2 evidence. The branch remained clean at 0192e08348d7be2e5fd60f94abbdfbc52c249bdb and origin/codex/ios-runtime-infra was up to date. origin/codex/phase5b-ios still has no commits missing from this branch.

 cargo test --release -p wsapple passed all 17 wsapple unit tests and the phase1 integration output. python -B -m unittest discover -s iNT/tests -p ipa.py -k Launcher passed all 26 IPA launcher tests. A full cargo test --release --workspace attempt reached the existing CMake build but stopped because the cached wsm-dynarmic-sys build directory was created with the Ninja generator while this invocation selected NMake Makefiles. No source files were changed by that failed attempt.

The latest labeled real IPA evidence remains under .local/phase5b/21RK00A5CD-d27ap-24C69-labeled-rebuild, with host and guest metadata in experiment.json and all nine PNG captures. Windows 10 22H2, physical IME candidate selection, and manual taskbar interaction remain unverified.

## 2026-12-23T07:11:32.9025159+08:00 — Continue Phase 5B completion audit

Confirmed the checkout remains on origin/codex/ios-runtime-infra. The fetched origin/codex/phase5b-ios tip contributes no missing commits. The current host is LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Microsoft Windows 11 Pro x64 build 26300. Hyper-V reports no registered VMs and C: has about 22.08 GiB free. The Microsoft Windows 10 download page responds with HTTP 200, but the current capacity is below a practical Windows 10 installation plus test workspace, so no Windows 10 22H2 guest was created.

Repeated the focused release checks. `cargo test --release -p wsapple` passed 17 unit tests and phase1 integration. The IPA launcher suite passed 26 tests. Retried `cargo test --release --workspace` with Visual Studio's installed Ninja generator, which passed configuration and reached compilation. The CMake install step then failed because its generated install script targeted `C:/Program Files (x86)/wsm_dynarmic_bridge/lib` and lacked write access. This workspace check remains incomplete.

The local checkout contains Calculator and FileManager IPAs but no routing IPA, so the labeled real routing regression could not be repeated. Rechecked the prior labeled evidence directory and its `experiment.json`. It identifies the host as LENOVO 21RK00A5CD / Windows 11 Pro build 26300 and the guest as iPhone14,7 (d27ap) / iOS 27.3 build 24C69. Its nine captures include `routing-online.png`. Windows 10 22H2 and manual physical taskbar interaction remain unverified.

## 2026-12-23T07:18:02.8062727+08:00 — Repeat labeled iOS application network mode regression

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Microsoft Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. `python -X utf8 -B integration/ios_window_network.py --sysroot .local/ios-24C69/firmware` passed with exit code 0. TapLamp's guest process command lines confirmed default `off`, explicit `client` and `loopback` modes. Invalid shortcut and CLI values were rejected. Reactivating the same default or client window retained the mode originally passed to its process. This regression checks mode propagation and persistence. It does not issue an external network request or replace the separate real G2 routing IPA test.

The run log and separate host/guest labels are under ignored `.local/phase5b/21RK00A5CD-d27ap-24C69-network-20261222T231711Z/`. `experiment.json` records the run timestamp in UTC and identifies the Windows host separately from the iOS guest. The current checkout has no routing IPA, so the real framework and live G2 test could not be repeated in this pass. Existing full IPA evidence remains separately labeled under `.local/phase5b/21RK00A5CD-d27ap-24C69-labeled-rebuild`.

## 2026-12-23T07:56:31.4731244+08:00 — Preserve writable and displaced iOS memory entries in the WSM bridge

Host LENOVO 21RK00A5CD, Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest synthetic ARM64 boot IPC probes, no device firmware. Two existing bootstrap and registered-right tests stopped at the first writable pixel acknowledgement (guest exits 152 and 153). The Rust staging list omitted the live writable and displaced reader tags already emitted by the iNT host. Added both to the host-only list. File leases still use the separate read-only path. Extended the bridge test to check both ordinary snapshots and staged sharing, including updates from the writable alias back to the sender.

Rebuilt with iNT/tools/wsm/phase3/build.ps1 -RuntimeOnly and installed the matching local DLL into iNT/build. Release IPC tests passed 34/34 and bridge tests passed 31/31. The native run with the pending mincore probes passed all 65 cache and system tests including both previous failures. No changes to guest descriptor policy or test expectations.

## 2026-12-23T08:06:14.3963408+08:00 — Reuse Darwin page residency queries across iOS modes

Adapted the Phase 5A `mincore` work from `20c42c9` for both iNT Application Mode and system boot. Walk resident guest pages without faulting in the queried range. Distinguish anonymous memory, mapped dyld cache pages, unmapped reservations, and lazy file pages. Preserve file origin across shared remaps and Mach memory entries, including read-only file descriptors passed through the WSM bridge. Guest probes cover mapped and unmapped pages, invalid arguments, copy and shared remaps, local file views, lazy resources, and cross-process file leases.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest synthetic ARM64 probes with synthetic dyld cache and boot IPC fixtures. The refreshed `./iNT/build.ps1 -Test` run passed all 65 native tests with the previously rebuilt WSM bridge. The log is saved in ignored `.local/phase5b/21RK00A5CD-d27ap-24C69-mincore/build3.log`. A separate real-iOS run covers Application Mode. This synthetic run did not boot SpringBoard with real firmware.

## 2026-12-23T08:09:11.0806150+08:00 — Require host and guest labels in saved Phase 5B evidence

Require a nonempty guest model for saved Phase 5B evidence in both PowerShell and Python. Collect host identity and firmware metadata once, then reuse them in the experiment report, activation report and screenshot labels. Use the installed bundle identifier for the activation report. Eight activation and evidence tests passed, including missing-label rejection. Both real suites also passed 17 wsapple tests and 26 IPA launcher tests each.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, 31.49 GiB RAM. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Native runtime commit 06199a9 and iNT host SHA-256 6d9739a747fe069154bc0312d4d81c03acfec75b1de814fee8568be7ef918ee1. Routing bundle moe.railway.ios 2.5.3 build 130, IPA SHA-256 e5dc293057355374421d3781c144c4b574aa2611221dc399631df5e125a89bc5.

The routing-only suite verified and mapped the embedded framework, restored Favorites in the original process and window, and passed a live G2 query with TLS trust evaluation. The preceding 64 restores measured P50 222.6854 ms and P95 640.7618 ms. P95 exceeded 500 ms with eight samples above the limit. The three-app offline suite used the same binary and harness hashes and passed Calculator isolation, temporary cleanup, FileManager cancel and UTF-8 save, and the routing framework and Favorites checks. Its 64 restores measured P50 216.8072 ms and P95 255.1948 ms. Both values met their limits on this run. The tail-latency discrepancy is still open.

Compared the JSON labels and all 12 PNG metadata blocks in `.local/phase5b/21RK00A5CD-d27ap-24C69-mincore/routing-20261223T000321Z` and `.local/phase5b/21RK00A5CD-d27ap-24C69-mincore/full-suite`. Both real suites used a private Win32 desktop. Windows 10 22H2, Windows on ARM64, physical IME candidate selection and manual taskbar switching remain unverified.

## 2026-12-23T08:20:47.6762968+08:00 — Record the Phase 5B acceptance rerun and remaining coverage

The Windows host was LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. The iOS guest was iPhone14,7 (d27ap), iOS 27.3 build 24C69. Phase 5B reran the 交路查询 2.5.3 build 130 IPA with the same native host, launcher and harness digests as the two earlier runs. The regression verified and mapped EMURoutingTrackerFramework, retained Favorites across 64 restores in PID 47964 and HWND 17897190, and returned live G2 train and date rows after timing ended. P50 was 227.368 ms, P95 was 312.4679 ms, and the maximum was 337.1673 ms. Both targets passed. The first Favorites capture validated in all samples. Compared both JSON reports and all four PNG labels under .local/phase5b/21RK00A5CD-d27ap-24C69-mincore/controlled-20261223T001510Z.

Kept the earlier 640.7618 ms P95 in the acceptance table. Across its eight samples above 500 ms, the largest delays occurred before the restore request or between the asynchronous return and the observation that the window was restored. All eight passed the first capture. The latest repeat fell within both targets and the cause of the earlier tail remains open. The interactive Calculator shortcut created a window. Computer Use returned the lock screen for both captures. Taskbar switching and physical Microsoft Pinyin candidate selection remain pending. The private desktop suite covers matching shell and window identities and the FileManager composition, cancel and UTF-8 save path. Windows 10 22H2 and Windows ARM64 execution remain pending.

On the same Windows host, cargo test --locked --release --workspace passed 312 top-level tests. The log includes another six passes from subprocess invocations of tests counted in their parent suites. The 18 ignored tests require additional firmware, interactive desktop or Vulkan resources, or are manual diagnostics. The x64 Visual Studio developer environment and Ninja used a writable Cargo build directory under .local/t5b. See .local/phase5b/21RK00A5CD-d27ap-24C69-mincore/workspace-release.log.

The same native host also reached the real launchd early startup checkpoint with the same guest firmware in System Mode with networking off. The final checkpoint was the SpringBoard spawn request. The runtime exhausted its 1,500,000,000-instruction budget and exited 125. The collector passed its early checkpoint check. Full boot and desktop interaction remain unverified. See boot.json and experiment.json in .local/phase5a/21RK00A5CD-d27ap-24C69-06199a9-boot-20261223T001747Z.

Fetched origin before recording the audit. The branch already contains every commit from origin/main (f353b5e) and origin/codex/phase5b-ios (e0d5b9b).

## 2026-12-23T08:29:15.2687910+08:00 — Record the offline routing repeat and shared macOS regression

The offline routing repeat ran on LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. The guest was iPhone14,7 (d27ap), iOS 27.3 build 24C69. The native host, scripts and 交路查询 2.5.3 build 130 IPA matched the prior runs by SHA-256. Cargo rebuilt both Rust launchers, whose digests differ from the prior runs. The embedded framework mapped successfully. All 64 restores kept PID 2532 and HWND 18156224 and passed the first Favorites capture. P50 was 233.6305 ms, P95 was 330.3187 ms and the maximum was 350.8917 ms. All 64 native request timing pairs were present. The report and all three PNGs carry matching host and guest labels in .local/phase5b/21RK00A5CD-d27ap-24C69-mincore/tail-20261223T002346Z. The earlier 640.7618 ms P95 remains in the table with its unresolved cause.

The shared workspace loader passed the real macOS Phase 1 data-volume regression on the same Windows host. The guest was MacBookAir10,1 (j313ap), macOS 27.3 build 26C62. The test verified 82 cache files, A/B isolation and persistence, fresh temporary volumes and read-only system access across six guest invocations. The run log is .local/phase5b/21RK00A5CD-j313ap-26C62-phase1-20261223T002626Z.log. The macOS test measured functional compatibility of the shared loader.

Computer Use again captured the Windows lock screen. Prepared a separate offline FileManager shortcut and the disposable Example.txt fixture for the same iOS host/guest combination. The fixture contains UTF-8 `Start`. The shortcut and its labeled preparation record are under .local/phase5b/21RK00A5CD-taskbar-2026-12-23/editor-20261223T002706Z. Visible taskbar restoration, physical Microsoft Pinyin candidate selection, Windows 10 22H2 and Windows ARM64 execution remain pending.

The GitHub API confirmed that this branch already contained the current tips of main (f353b5e) and codex/phase5b-ios (e0d5b9b).

## 2026-12-23T08:47:25.4731029+08:00 — Measure the phases of iOS shortcut restoration

Record Windows QueryPerformanceCounter timestamps for the launcher entry, workspace lookup, native process creation and native activation handler. Correlate the timestamps with the existing restore request and content observations. The launcher records these stages for traced launches and appends them once the activation child exits. Older logs remain readable. The unit tests cover missing and malformed records plus the case where the native handler runs before the parent returns from process creation.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. The rebuilt native host has SHA-256 a0e650103073d2117daabaccdc976a4cd435a2af70eeda05c293a3f7ed884924. The three-IPA suite passed Calculator isolation and cleanup, FileManager composition, cancel and save, and 交路查询 2.5.3 build 130 framework mapping and live G2 query. All 64 timed restores retained PID 61052 and HWND 14226874 and validated their first Favorites capture. P50 was 216.2075 ms, P95 was 249.4113 ms and the maximum was 304.6932 ms. All new timestamps were present. The matching labels were checked in both reports and nine PNG files under .local/phase5b/21RK00A5CD-d27ap-24C69-activation-stages/20261223T004320Z.

The interval from the shell request to launcher entry was the largest interval in the slowest sample at 179.57 ms. Workspace lookup was at most 4.81 ms across the run. The earlier 500 ms tail did not recur. The first interval includes shell processing, process startup and argument parsing, so this result cannot assign the cost to any one of those steps. Nine evidence tests, 17 wsapple unit tests, 26 IPA launcher tests and the 65-test iNT IPA suite passed. The host session remains locked, and Windows 10 22H2 and Windows ARM64 execution remain unverified.

## 2026-12-23T09:02:05.8115908+08:00 — Select the native Windows host for iOS activation

Use IsWow64Process2 for the default fast activation host so an emulated launcher selects the same native executable as the IPA launcher. Keep explicit host paths authoritative. The Phase 5B harness selects the host by Windows OS architecture, records that architecture in experiment metadata, and lets the standalone network test exercise the default host path.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. The first offline routing run mapped the embedded framework and retained PID 44164 and HWND 20322492 through eight restores. P50 was 342.1514 ms and P95 was 1417.1653 ms. That run overlapped an ARM64 cross-build. The 64-sample repeat after the build mapped the same framework and retained PID 53780 and HWND 13112318. P50 was 210.4056 ms, P95 was 227.9408 ms, and the maximum was 239.7787 ms. All samples in both runs passed the first Favorites capture. Both runs used identical binary, harness and IPA digests. Verified the host and guest labels in both pairs of JSON reports and all six PNGs. The reports are in .local/phase5b/21RK00A5CD-d27ap-24C69-host-arch and the sibling directory ending in -repeat. The overlap is a possible timing factor. The cause of the slowdown is unconfirmed.

The locked WSApple release tests and nine activation and evidence tests passed. TapLamp passed the default host path and both directions of network reactivation. Cross-built iNT and both Rust launchers for Windows ARM64 and verified the PE machine types. The executable regressions ran on Windows 11 x64. Windows 10 22H2 and Windows ARM64 execution remain pending. The interactive desktop still reports LockApp and LogonUI. Manual taskbar and physical IME verification remain pending.

Fetched origin before committing. This branch already contains main (f353b5e), codex/phase5b-ios (e0d5b9b) and swarm-phase5a-qa-80673cfe (e268e99).

## 2026-12-23T09:08:04.1988178+08:00 — Record the full Phase 5B regression on the published build

Ran the three-IPA suite from cc50b79 on LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Calculator restored its result, kept the named environment separate and reclaimed the two temporary volumes. FileManager restored the edit sheet, preserved Start on cancel and saved Start中文测试 as UTF-8. 交路查询 2.5.3 build 130 mapped the embedded framework and validated Favorites on the first capture in all 64 timed restores. PID 15580 and HWND 5703510 stayed the same. The live G2 query returned train and date rows after iOS TLS trust evaluation. The suite exited successfully.

P50 was 215.0855 ms, P95 was 257.9074 ms and the maximum was 729.7062 ms. Two samples exceeded 500 ms. Both issued the restore request near 173 ms and were first observed restored near 682 ms. The interval includes the Windows asynchronous restore and the harness observation. The cause remains open. Compared the two reports and all nine PNG labels under .local/phase5b/21RK00A5CD-d27ap-24C69-cc50b79-20261223T010329Z and checked all timing fields and original process and window identifiers. The Windows session information API reported the console session locked. Interactive taskbar and physical Microsoft Pinyin checks remain pending. Windows 10 22H2 and Windows ARM64 execution remain pending.

## 2026-12-23T09:15:49.4091801+08:00 — Measure when the original iOS window handles restoration

Record the entry timestamp of a managed, traced window’s first non-minimized WM_SIZE after minimization. Match the original window’s trace to the activation helper’s request on the Windows performance counter. Read the trace after Favorites validation through an independent file handle. Older hosts and missing records produce a null timestamp. The x64 host rebuilt successfully. All 11 activation and evidence tests, 17 WSApple unit tests and 26 IPA launcher tests passed.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. The offline run mapped the embedded framework in 交路查询 2.5.3 build 130 and retained PID 7620 and HWND 34019068 through all 64 timed restores. The first Favorites capture passed every time. P50 was 211.3937 ms, P95 was 264.4669 ms and the maximum was 496.8344 ms. Both JSON reports and all three PNGs use matching host and guest labels in .local/phase5b/21RK00A5CD-d27ap-24C69-window-size-20261223T011301Z. Native host SHA-256 b182d40050cfd9eefbdea6d3730eca8202d7e2165facc79a5468fc32d767fe42.

The original window supplied timestamps in 61 of 64 samples. The slowest restore entered WM_SIZE 254.6927 ms after the request. The window was first observed non-minimized about 5 ms before handler entry and the first content capture passed. The cause of the delay remains open. The Windows console session remained locked. Taskbar, physical Microsoft Pinyin, Windows 10 22H2 and Windows ARM64 execution remain pending. The branch contains the fetched tips of main (f353b5e), codex/phase5b-ios (e0d5b9b) and swarm-phase5a-qa-80673cfe (e268e99).
## 2026-12-23T09:26:12.2071707+08:00 — Preserve routing query evidence on timeout

Save the frame the live routing check actually examined. Keep the timeout as a failure and annotate it with the count of guest TLS trust replies from the fresh launch. All 12 activation and evidence tests passed, including the success and timeout screenshot paths.

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. On 50f9fe9, the full real-IPA suite passed Calculator and FileManager, mapped the 交路查询 2.5.3 build 130 framework and preserved Favorites on the first capture in all 64 restores. PID 60916 and HWND 15800510 stayed the same. P50 was 211.5133 ms and P95 was 692.2067 ms. Seven samples exceeded 500 ms. Six recorded entry to WM_SIZE 336.0373–521.2530 ms after the request. The subsequent live G2 query timed out and the suite exited 1. The reports and eight labels were verified under .local/phase5b/21RK00A5CD-d27ap-24C69-50f9fe9-20261223T011635Z.

On the same host and guest, a fresh routing-only repeat passed G2 with train and date rows and successful guest TLS trust evaluation. The four labeled PNGs are under .local/phase5b/21RK00A5CD-d27ap-24C69-online-diagnostics-20261223T012127Z. The live repeat preceded the final checked-frame refinement. The slow restore and live query timeout remain open.

## 2026-12-23T09:50:46.3997080+08:00 — Compare Windows restore APIs and verify Microsoft Pinyin

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. Compared two ShowWindowAsync runs with two runs that posted the standard SC_RESTORE command. Each offline run mapped the real routing app's framework and passed all 64 first Favorites captures in the same process and window. Baseline P95 was 274.3983 and 273.2238 ms. Candidate P95 was 304.0858 and 274.3473 ms. The candidate showed no consistent gain, so the experimental source edit was reverted. The earlier delays over 500 ms did not recur. Verified both binary digests, the shared input digests and the host and guest labels in all four reports and twelve captures.

On the unlocked Windows desktop, the Calculator shortcut opened PID 5140 and HWND 10818114. Its history showed 2 + 3 = 5. The desktop tool did not expose a taskbar target. The FileManager shortcut opened PID 34944 and HWND 17174484. Microsoft Pinyin showed its candidate window for zhongwen, injected keys selected 中文, Cancel left the five original bytes and Save persisted Start中文 as 11 UTF-8 bytes. Recorded exact bytes in the local labeled interactive experiment. Physical keyboard input, clicking the taskbar, Windows 10 22H2 and Windows ARM64 execution remain pending.

## 2026-12-23T09:59:17.8701988+08:00 — Repeat the full iOS application acceptance with live routing

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69. The three real IPA suite passed Calculator state, isolation and temporary cleanup, FileManager edit restoration, Cancel and UTF-8 Save, and the 交路查询 embedded framework and online G2 row checks. All 64 timed Favorites restores retained PID 13132 and HWND 16389562 and passed the first capture. P50 was 233.3321 ms and P95 was 255.2239 ms. The live run ended successfully with iOS TLS trust verified. Checked the guest and host labels in both JSON reports and all nine evidence PNGs under .local/phase5b/21RK00A5CD-d27ap-24C69-final-3a66b38.

## 2026-12-23T11:22:30+08:00 - Raise IPA installation budget for real Unity bundles

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest label for the new experiment is iPhone14,7 (d27ap), iOS 27.3 build 24C69. The local Phigros IPA is version 4.2.0 build 5 with SHA-256 25B8F63B7933F38DC986E688CBCEAACDD685DBBE2B1D3EEF1B4A570C85214FAB. Its archive expands to 2,676,903,790 bytes and was rejected by the previous 2 GiB installer budget before any files were staged. Raised the archive-wide install budget to 4 GiB and added an environment-gated real-IPA installation regression that verifies the bundle identifier, executable and embedded UnityFramework. Per-image and helper limits remain unchanged. The first isolated install attempt is recorded as a pre-change rejection with exit 125.

## 2026-12-23T11:36:00+08:00 - Advance Phigros past debugger detection

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest label for this experiment is iPhone14,7 (d27ap), iOS 27.3 build 24C69. The real Phigros 4.2.0 build 5 IPA was launched from the isolated installation with UIKit auto-presenter, 1280x720 capture, client networking and full trace. The initial run reached UnityFramework and then stopped at UnityAppController.mm debugger-attached assertion because KERN_PROC_PID returned ENOENT. Added a caller-sized zeroed kinfo_proc response for the current guest PID, which correctly reports no debugger in this runtime. The next run passed that assertion and advanced to Unity initialization, then exposed missing sysctl.proc_native and kern.osversion named entries. Added those entries using the existing 24C69 guest identity. No Metal frame was claimed. The corrected run still ended before a frame with an unmapped guest read, so graphics and audio latency remain unmeasured.

## 2026-12-23T13:53:48.6285428+08:00 — Honor nested Mach thread holds in the translated iOS scheduler

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Use live thread send rights and a per-slot hold count. Keep paused CPU contexts and completed waits queued. Select only runnable contexts for rotation and workqueue upcalls. Trace compact thread and host I/O MIG replies separately from transport status.

The two-pthread progress test exited 8 before the change and 0 afterwards. Firmware pthread create/join and condition tests passed. Phigros 4.2.0 build 5 (1280x720, client networking) passed thread_suspend but aborted at thread_get_state flavor 6 count 68, exit 125 without a frame. Host I/O main returned -303. Renderer remained Null Device and FMOD selected nosound. An earlier window run also aborted before any gameplay. WSM release GPU and display tests passed 9 checks including Vulkan BGRA readback and DXGI. These host checks do not establish guest Metal output. Both 5A and 5B main cache files contained Metal and QuartzCore and matched by SHA-256.

## 2026-12-23T14:05:01.4959869+08:00 — Return ARM64 register state for live iOS threads

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Implement the Darwin flavor 6 count 68 MIG reply from active or saved CPU state. Reject short buffers and unavailable contexts. Include queued wait results without restoring another thread. The two firmware pthread tests passed, including the short buffer, SP and PC checks. A 4 billion instruction Phigros run reached its budget. The longer 1280x720 window test completed 27 suspend, register read and resume sequences and reached PhysX and Odin initialization. Foundation then trapped following a missing GameCenterFoundation bundle lookup. No playable frame was confirmed. A successful remote fetch showed no missing commits from main or codex/phase5b-ios.

## 2026-12-23T14:07:33.7223579+08:00 — Extract iOS graphics and Game Center framework resources for application workspaces

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Extend the shared UIKit extraction list consumed by the Rust workspace and desktop library. Extracted four original bundles from the matching IPSW. An initial hard-linked staging tree hit the filesystem link restriction on libobjc-trampolines. Repeated with independent copies. Phigros 4.2.0 build 5 then read GameCenterFoundation localization successfully and progressed to UI/Default before a libunwind trap at +0x3890 on thread 61. No frame. Trampoline, UIKit views and offscreen firmware tests all passed against the staged sysroot.

## 2026-12-23T14:20:14.5313894+08:00 — Expose process-local IOSurface to iOS display clients and probe Metal discovery

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Register only the I/O main and IOSurface root for display clients outside boot mode. Trace matching dictionaries. Verify boot services stay absent in the port suite. A new guest firmware regression uses original IOSurface and CoreFoundation to allocate a 17 by 3 BGRA buffer, write the final pixel and read it back after relocking. It passed along with trust_ports, TapLamp, display, UIKit image and views, render displays and pthread create/join.

The standalone guest Metal probe exited 1 with no device before and after. Host I/O main changed from -303 to success. Both the probe and Phigros query IOAcceleratorES and receive an empty iterator. Both slices of the existing reims-graphics bundle declare macOS platform 1 and import versioned macOS frameworks. No iOS accelerator was advertised. The Phigros trace also shows repeated com.apple.audio.AURemoteIOServer lookups and the same libunwind trap.

## 2026-12-23T14:44:33.2833781+08:00 — Report Darwin ARM64 process identity and firmware build

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Replace the caller-sized empty process response with a fixed 648-byte user64_kinfo_proc. Share start time and executable naming with proc_info, use guest credentials, reject writes and short records, and use the mounted XML SystemVersion.plist for kern.osversion. Verified offsets against the Darwin arm64 definitions in x/sys. The rebuilt guest sysctl test exited 0 including PID, effective UID, parent PID, sizing and error cases. Phigros 4.2.0 build 5 in a 1280x720 window with client networking reached libunwind+0x3890 on thread 61 and exited 125. Unity reported Null Device and FMOD selected nosound. An isolated C++ throw and catch reproduced this trap with plain arm64 frames. A separately compiled signed-return sample exited 0.

## 2026-12-23T14:55:23.3261796+08:00 — Probe iOS RemoteIO startup and render callbacks

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Build an output-only RemoteIO test with the iOS AudioToolbox client. Log each OSStatus and count frames from actual callbacks. Require callback delivery before reporting success. Rebuilt the guest objects and linked the test suite with ld64.py. With and without matching 24C69 AudioToolbox, AudioToolboxCore, AVFAudio and CoreAudio resources in the independent staging tree, creation and callback registration returned 0. AudioUnitInitialize returned 268435459 (MACH_SEND_INVALID_DEST), disposal returned 0 and the probe exited 4. No audio was played. The trace includes unresolved AURemoteIOServer requests. The arm64e dispatch, pthread and application IOSurface tests passed. Fetched origin and verified main and codex/phase5b-ios had no missing commits.

## 2026-12-23T15:02:27.7601301+08:00 — Trace local bootstrap lookup results separately from Mach transport

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Report the port and XPC error from the reply builder, avoiding a second parse of each traced lookup. Restrict service names to printable characters. The denied libnotify control passed. After correcting a test regex and limiting failure output to the matching line, both TapLamp window modes passed. Phigros 4.2.0 build 5 in a 1280x720 window reported 10 AURemoteIOServer and 7 AudioSession lookups with port zero and error 124, then exited 125 at libunwind+0x3890. The standalone RemoteIO client saw the same missing endpoint and returned MACH_SEND_INVALID_DEST from initialization.

## 2026-12-23T15:10:16.7116639+08:00 — Exercise mixed ARM64 C++ exception frames

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Compile the thrower and handler separately and verify the value and order of the two destructors in the guest. Run with iNT/tests/unwind.py and the extracted sysroot. The signed-return pair exited 0. The plain pair and both mixed configurations exited 125 at libunwind+0x3890, reproducing the Phigros 4.2.0 build 5 failure independently of Unity. Keep a failing exit code when any combination fails.

## 2026-12-23T15:36:54.2390036+08:00 — Align translated arm64 return addresses across dyld frames and stage Game Center UI

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Select a consistent instruction-pointer convention across plain ARM64 applications and shared-cache frames. Keep private data signing and the full ARM64e configuration. This is a compatibility policy for translated execution. The four throw and catch cases went from 1/4 to 4/4. Enable the matrix in firmware runs. ARM64e dispatch and pthread checks and eight firmware checks passed.

Phigros 4.2.0 build 5 passed the previous libunwind failure and exposed an uncaught GameCenterFoundation nil array element. Extracting the matching GameCenterUI, GameCenterUICore and GameKit bundles resolved that exception. The 1280x720 client-network window ran until the 120 s budget (exit 125) with 190 UIKit idle submissions. A separate four-frame wait and close exited 0 with a solid black RGB capture. Unity selected Null Device and FMOD selected nosound. No gameplay or latency measurement yet.

## 2026-12-23T16:08:16.7575733+08:00 — Advance queued UIKit taps and measure guest submission time

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Advance the existing run-loop timer after an interactive press with pending input and again after a tap release. Preserve separate delivery turns, idle polling and the pan path. Check all 20 callbacks and retain the raw timing samples. The original and updated DialogProbe screenshots matched byte for byte. Detect the horizontal alert buttons as well as the stacked layout and still require both actions and their resulting colors.

All 17 lifecycle tests passed. SceneLifecycleProbe at 320x480 measured 67.2 ms median and 83.1 ms P95 before the change, then 19.0 ms median and 23.7 ms P95 in the full run, including a 78.0 ms first tap. This interval covers guest input dequeue through submission only. Phigros 4.2.0 build 5 captured a solid black 1280x720 frame and closed with exit 0. The Metal probe returned 1, RemoteIO initialization returned 268435459 and the isolated audiomxd terminated with CAXException. Gameplay, host scanout and audio latency remain unverified.

## 2026-12-23T16:26:33.2293685+08:00 — Stream bounded stereo PCM from iOS application clients to Windows WASAPI

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Use the process-local presentation port for bounded interleaved float output. Copy guest samples synchronously before handing them to a lazy shared-mode render endpoint on the execution thread. Keep audio transfers independent of input and clipboard state. Report space and short writes without blocking the guest scheduler. Do not open capture devices or system-mode services.

The optional iNT/tests/audio.py test sends 4,800 frames at 48 kHz from ARM64 and checks bad addresses and rates, partial transfers, padding and device clock progress. Closing at the first empty client buffer initially gave 29,488 ticks at 384 kHz. Keeping the endpoint alive for two more buffer durations produced 38,400 ticks and exit 0 twice. Capacity was 1,056 frames, with 10 and 11 short writes. Frame transport, display, application IOSurface and render display tests passed. The separate original RemoteIO and Unity clients still need integration.

## 2026-12-23T16:48:25.8814698+08:00 — Drive Windows playback from an application-local RemoteIO AudioComponent

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Use the public process-local AudioComponentRegister API from the application bridge. The matching system component remains enumerable. Support one output stream with a joinable ARM64 render thread, time stamps and bounded mono or stereo Float32 and signed 16-bit conversion. No microphone or boot services are exposed. The standalone system client remains available without the bridge.

Both audio tests passed. The original silent callback rendered 1,536 frames. A 512-frame maximum interleaved signal exercise produced 21 callbacks, 10,176 submitted frames, 9,972 nonzero frames and an advancing WASAPI clock. The earlier capture-mode attempt returned 125 because this audio-only probe submitted no picture. The interactive probe exited 0. Three window tests and strict compilation passed. Phigros 4.2.0 build 5 at 1280x720 registered and later opened the component, but FMOD had already fallen back to nosound. Capture and close exited 0 with a black frame and Null Device.

## 2026-12-23T17:19:09.0064895+08:00 — Negotiate shared AVAudioSession playback and test in-process rate switching

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Negotiate ambient playback and buffer duration through the application bridge. Open WASAPI on activation or unit initialization. Serialize endpoint transitions separately from the render callback and defer rate changes while a unit owns the device. Continue forwarding unsupported categories and routing to AVFAudio.

Strict compilation, PCM, silent and signal RemoteIO probes and all 17 lifecycle cases passed. One process delivered 9,714 frames at 24 kHz (9,520 nonzero) then 9,696 at 48 kHz (9,502 nonzero). Both device clocks advanced. The probe checked timestamps, a 10 ms slice limit and matching guest and host counts.

Phigros 4.2.0 build 5 used 249 and 530 real callbacks at 24 and 48 kHz. All 60,387 and 299,328 frames were silent. Four-frame capture exited 0 with one black color at 1280x720. A separate 12-submission trace observed Unity creating and scheduling its display link without receiving a callback.

## 2026-12-23T17:28:56.1041712+08:00 — Deliver main-loop CADisplayLink callbacks to application images

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Reuse the local compositor timer and the original run loop modes. Check the target image and callback signature, respect pause, background and preferred frame rate, and provide monotonic media timestamps. Retain the link and target through self-invalidation. Keep UIKit scroll integration separate.

The SDK-free scene probe changed the captured center pixel from the initial blue to green after callbacks with and without an argument, pause, removal, rescheduling and invalidation. Strict compilation, both paging tests and the 17 lifecycle cases passed. The 20-tap run measured 26.0 ms median and 31.8 ms P95 from dequeue to submission. This run overlapped host file enumeration and does not establish a latency improvement.

Phigros 4.2.0 build 5 at 1280x720 progressed from zero observed Unity callbacks in the control to at least 420 application callbacks over 14 UIKit submissions. The application reported a local bundle provider failure after opening and reading all 1,216 bytes. The capture still contained a single black color, Unity selected Null Device, and all 61,347 and 576,288 submitted audio frames were silent.

## 2026-12-23T17:38:35.3012976+08:00 — Share a Vulkan BGRA8 clear and readback operation across display clients

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Extend the optional WSM reims bridge with a versioned, synchronous render pass taking an RGBA clear color. Use the same locked texture cache, queue, completion check and padded readback as the upload path. Older libraries still support blits. The new operation rejects non-finite colors and invalid lengths.

Host-only tests used an Intel Arc 130T, driver 32.0.101.8991. All six wsm-display and four wsm-vgpu tests passed including Vulkan, D3D12 and DXGI. Two clear colors at each of 17x3, 1280x720 and 1x1 matched every active pixel and preserved padding. The runtime reports a possible color conversion precision difference from Metal. No guest device was exercised in this step.

## 2026-12-23T17:46:25.3315106+08:00 — Submit bounded iOS render passes to the shared Vulkan backend

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Connect the ARM64 application presentation service to the opt-in WSM_REIMS_DLL clear entry point. Keep the DLL path under host control. Validate dimensions, byte count, address arithmetic and finite color components before synchronous BGRA8 readback. Keep audio and graphics transfers independent of one-shot UI state.

On Intel Arc 130T driver 32.0.101.8991 the guest probe verified two colors across 77,361 pixels, then captured a 321x241 bitmap with RGB (51,102,153). Bad sizes and destinations failed. Without a configured backend the probe returned 2 and produced no bitmap. Strict guest compilation, module boundaries, five display tests and both audio tests passed.

Phigros 4.2.0 build 5 with the DLL configured still selected Null Device after an empty IOAcceleratorES lookup. The 12-submission run logged at least 360 application callbacks and a local asset provider failure. All 64,227 and 522,048 audio frames were silent. The 1280x720 bitmap was black. The new command transport alone does not provide an iOS Metal device.

## 2026-12-23T18:20:24.4515278+08:00 — Load an opt-in iOS Metal device and submit Vulkan-backed clear passes

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Intel Arc 130T driver 32.0.101.8991. The application-local signed MH_BUNDLE is staged only with IUWP_METAL=1 and WSM_REIMS_DLL. Use the drive-rooted path for the pinned loader after checking the virtual paths. Expose IOAcceleratorES and the registry ID through IOKit. Implement buffer allocation, automatic heap range reuse, shared BGRA8 textures and synchronous clear and store commands. Firmware files stay unchanged. Removed the diagnostic lab hard links that caused normal firmware link validation to reject SystemVersion.plist.

Both GPU tests passed, including disabled and absent plug-in cases, a modified image rejected at load, the original Metal probe, automatic heap exhaustion and reuse, two 37x19 render pass readbacks with row padding, descriptor snapshots, deferred submission and an incomplete encoder. The direct 321x241 capture also matched. The modules check, two audio tests, five firmware display tests, catalog and IPA tests passed. The separately enabled real Phigros 4.2.0 build 5 installation passed. The 20-sample lifecycle input probe measured UIKit dequeue to submission at median 20.501 ms and P95 26.186 ms, excluding hardware and audio.

Real launch phigros-metal-20261223T182000+0800.log reached Unity Metal device initialization after a verified Vulkan clear. Unity read a null display surface at UnityFramework+0x14904, exiting 125 before a usable frame. Shader pipelines, drawable presentation, game audio and end-to-end latency remain unverified. Fetched origin with no missing main or codex/phase5b-ios commits.

## 2026-12-23T20:28:56.6501838+08:00 — Use the Vulkan adapter identity for Unity Metal initialization

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

The WSM bridge now exposes the default Vulkan adapter name through a bounded C ABI. The host copies that name into the per-application IOAcceleratorES registry property and the guest Metal device returns it from -name. This preserves conservative capability answers while avoiding Unity's generic-device path. The plug-in also retains the IOKit model property for the translated iOS guest.

On the labeled host LENOVO 21RK00A5CD with Intel Arc 130T driver 32.0.101.8991 and guest iPhone14,7 build 24C69, GPU regression tests passed again. A real Phigros 4.2.0 build 5 run initialized Metal as Intel(R) Arc(TM) 130T GPU (16GB), created display-link callbacks and ran until the enlarged execution budget expired. The captured BMP was 1280x720 and fully black because drawable presentation and Unity shader/pipeline work are still unavailable. Audio remained silent with 132,261 submitted frames in this run. The existing asset-provider EOF error remains. This run reached the game runtime beyond the earlier null surface crash, but it did not establish audible output or playable rendered frames.


## 2026-12-23T20:48:00+08:00 — Exercise the Metal presentation boundary and rerun the labeled Phigros workload

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64. The real IPA is Phigros 4.2.0 build 5, SHA-256 25B8F63B7933F38DC986E688CBCEAACDD685DBBE2B1D3EEF1B4A570C85214FAB.

The Metal render-pass commit now submits the successfully cleared BGRA8 target through the existing presentation transport. The device accepts Unity's max-command-buffer-count queue selector. The regression captures that submitted frame and checks its dimensions and uniform color, while retaining descriptor snapshot, heap reuse, invalid-bundle and direct Vulkan tests. The duplicate declaration introduced during this change was removed before build.

The build, GPU, module, audio, five firmware display and all 17 lifecycle tests passed. The lifecycle input dequeue-to-submit samples had median 22.081 ms and P95 29.014 ms in this run. The two audio regressions continued to produce nonzero test signals where requested.

A fresh real Phigros launch with IUWP_METAL=1, the pinned WSM DLL, client networking and a 1280x720 capture initialized Metal as Intel Arc 130T and reached Unity's display-link activity. Its captured frame was still black. Unity reported repeated MTLCompilerService XPC_ERROR_CONNECTION_INVALID failures and Hidden/InternalErrorShader fallback messages. The encrypted asset provider still rejected /App/Data/Raw/aa/iOS/584281739b355980d23720afec155ffc.bundle. The Phigros audio callbacks submitted 129,975 frames with zero nonzero samples. This change therefore improves the verified presentation boundary and queue compatibility, but does not claim shader rendering, drawable presentation, playable Phigros, audible IPA output or end-to-end hardware latency.

## 2026-12-23T20:57:00+08:00 — Follow Unity's queue and blit selector surface

The labeled Phigros window run exposed the next ordinary Metal compatibility selectors. The queue now accepts commandBufferWithDescriptor: and commandBufferWithUnretainedReferences, preserving the descriptor's retained-reference and error-option values. A minimal blit encoder surface now handles endEncoding, resource synchronization, texture copies and buffer-to-texture copies without changing the clear transport. The implementation remains conservative and does not report shader or drawable support.

The GPU regression still passes both tests after rebuilding iUWPGPU. A subsequent Phigros window run progressed beyond commandBufferWithDescriptor: and reached a copyFromBuffer:...toTexture:...options: call. It then stopped on that newly observed selector before any rendered frame. This is an incremental compatibility finding, not evidence of playable rendering or audio output.

## 2026-12-23T20:58:12.7314607+08:00 — Diagnose reported iOS interaction stalls against measured presentation evidence

Created the Chinese Phase 5A/5B research report in `研究报告.md` after cross-checking local startup reports and the original shell-restore JSON, guest UI scheduling and BGRA snapshot paths, iDroid commit `a64df1c`, and the earlier lifecycle timings. Kept boot-to-first-frame, shell restore-to-Favorites, input-to-submit, and observed desktop frame changes as separate measurements, including the independent 20.501/26.186, 26.027/31.793 and 22.081/29.014 ms guest input-to-submit records without reading them as a monotonic trend. Interpreted the user's calculator, settings/history, interactive menu, route tabs and vehicle-list observations as distinct uninstrumented workloads, and explicitly kept suspected app/network work separate from the verified host renderer and guest translation paths.

## 2026-12-23T21:02:00+08:00 — Advance the real Phigros Metal command path

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

The real Phigros window run progressed past buffer-to-texture blits and reached command-buffer debug-group and completion-handler calls. The Metal plug-in now accepts those selectors and invokes completion blocks synchronously because command submission is synchronous. A fresh run passed the debug-group stage and entered Unity shader compilation, with repeated MTLCompilerService XPC_ERROR_CONNECTION_INVALID messages. It ended by guest execution budget, without a selector exception. Phigros audio submitted 824,928 frames in that run and remained unverified for nonzero samples in the game path.

The independent Metal GPU regression passed both tests after rebuilding the plug-in. Modules, the two audio tests, five firmware display tests and the prior lifecycle suite remain green. The new methods do not claim shader compilation, drawable presentation, playable Phigros or audible game output. The untracked research report already present in the workspace was left untouched.

## 2026-12-23T21:17:08.1066671+08:00 — Defer Metal blits and completion blocks until command submission

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Correction to ea5a81e and a225713. Those versions accepted blit messages without copying data and called completion handlers at registration. The 129,975 silent frames in the earlier 20:48 entry came from a window run. The black image came from a separate capture.

Record ordered buffer fills, buffer uploads and texture region copies. Validate before executing, preserve retained and borrowed resource lifetimes, and order locks across queues. Copy native blocks and call them in order outside the queue lock after publishing terminal status. Both GPU tests passed with rebuilt guest binaries. The probe checks padded uploads, early releases, vertical overlap, invalid pitch, multiple encoders, descriptor snapshots, completion reentry and duplicate commit.

Phigros 4.2.0 build 5 window trace phigros-window-20261223T211402+0800.log ended at the 45 s execution limit with exit 125. The first audio stream stopped with 135,027 silent frames. The compiler connection and local asset provider failed again. No playable output verified.

## 2026-12-23T21:24:05.5033521+08:00 — Present only explicitly scheduled Metal drawables

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Connect CAMetalLayer acquisition for the opt-in device to a shared BGRA8 target. Submit it on present or at successful command buffer commit. Keep ordinary render targets offscreen. Bound tracing separately for texture creation, acquisition, presentation and command status.

Both rebuilt GPU tests passed. The first capture contained the exact 7x4 cyan patch on a red 37x19 drawable after two offscreen clears. Module, audio, five firmware display and 17 lifecycle tests passed. The 20 UIKit dequeue-to-submit samples had median 27.8365 ms and P95 35.309 ms, excluding audio and scanout.

Phigros 4.2.0 build 5 capture phigros-drawable-20261223T212309+0800.log exited 0 with a black 1280x720 bitmap, no observed drawable acquisition, a failed first encoder submission and compiler and provider errors. Unity requested combined shader-read and render-target usage, plus additional texture formats and private storage.

## 2026-12-23T21:28:43.4780677+08:00 — Trace iOS startup and interaction delays in Calculator and EMURoutingTracker

Completed the Chinese Phase 5A/5B report using WSApple 1edf4a1 and iDroid a64df1c. Estimated elapsed times from intact guest clock lines on both sides of each event. Separated delays before the next UIKit poll from work between that poll and submission. The logs do not identify individual controls or measure physical scanout. Documented the limits of older traced builds and the different Windows test hosts.

Rechecked three application startup traces, four release-to-submit intervals, 71 consecutive submissions and the three Phase 5A readiness reports. Recomputed the nearest-rank percentiles in all 29 restore reports (1,308 samples). Checked Markdown tables and local evidence paths. No product code changed and no application was launched for this analysis.

## 2026-12-23T21:32:17.9902425+08:00 — Upload Metal texture subresources with checked row and image strides

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Store each mip chain within the 64 MiB allocation limit and share its addressing between CPU transfers and deferred blits. Handle shared and private textures, cube faces, array slices, 3D volumes and combined read and render usage. Keep CPU accesses restricted to shared storage. Coalesce tightly packed rows and count only executed transfers. The clear path still requires BGRA8.

Both rebuilt GPU tests passed, including padded 1-, 2- and 4-byte texels, private-to-shared copies, untouched adjacent levels and slices, discard and invalid descriptors. Phigros 4.2.0 build 5 trace phigros-textures-20261223T213036+0800.log reached two 720x1280 drawable requests. A zero-copy blit and a subsequent 65,536-byte copy both completed. The run exited 125 at addScheduledHandler: before a verified frame. The first stream submitted 130,581 silent frames.

## 2026-12-23T21:36:31.2304241+08:00 — Deliver Metal scheduling callbacks before completion notifications

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Copy scheduled blocks, drain them before completion blocks outside the synchronous queue lock, and expose the absence of a heap on device-owned textures. Both rebuilt GPU tests passed including nested submission, wait, duplicate commit and callback ordering.

Phigros 4.2.0 build 5 trace phigros-textures-20261223T213403+0800.log exited 0 with four sampled successful presentations and a black 720x1280 capture. Both streams were silent across 501,221 frames. Unity requested depth and stencil attachments on clear and load passes, which this revision rejected. Compiler and provider errors persist.

## 2026-12-23T21:43:40.7261734+08:00 — Validate Metal depth and stencil clears through private texture readback

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

The iOS Metal plug-in snapshots depth, stencil and color attachment actions, validates matching targets and accepts viewport and scissor state. Clear/load/store operations preserve individual D32S8 aspects in guest backing storage. Combined fills double the initialized prefix. Ordered texture-to-buffer blits extract depth or stencil with the same option bits as the shared Vulkan backend. Checked offsets and strides protect row padding. The fixture tests independent clears, load preservation, descriptor reuse, invalid transfers and exact pixels.

Strict builds and both GPU tests passed, along with 1 module, 2 audio, 5 display and 17 lifecycle tests. UIKit input dequeue to submission measured median 30.3255 ms and P95 45.083 ms over 20 events. This excludes host input, scanout and audio. Phigros 4.2.0 build 5 capture 20261223T214120+0800 reached successful Metal presentation and a 65,536-byte blit. All 921,600 pixels remained black and both streams were silent (136,581 and 367,360 submitted frames). Compiler service errors persist. Draws and audible game output remain unverified.

## 2026-12-23T21:49:45.9158912+08:00 — Add a labeled Metal and audio regression for installed iOS applications

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Trace bounded synchronous source, library data and pipeline outcomes without logging shader text. Reuse the Windows experiment metadata collector and installed IPA manifest. The integration test checks presentation, image variation, compiler errors, pipeline failures, RemoteIO nonzero frames and WASAPI clock and frame counts. It defaults to offline networking. A fresh directory per run prevents stale captures. A passing smoke test cannot establish playable content or physical latency.

Both GPU tests passed. Synthetic trace checks covered success, a missing capture, a nonzero process exit, a stopped clock and a frame count mismatch. Phigros 4.2.0 build 5 with client networking produced av-20261223T214823+0800. The process exited 0 but the new test exited 1. Four samples presented, the frame was black, all 12 sampled source requests and both sampled pipeline creations failed, and no binary library requests were observed. All 536,947 game audio frames were silent.

## 2026-12-23T21:56:09.1003973+08:00 — Keep WASAPI queue tuning opt-in and distinguish silence from a stalled clock

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

IUWP_AUDIO_LOW_LATENCY=1 requests a shorter supported shared period and limits queued audio with room for scheduling jitter. The refill budget grows after an empty refill and recovers after one stable second. Empty queries at open and drain report a consistent endpoint capacity. Both PCM configurations drained 4,800 frames and RemoteIO silence, signal and rate switching passed. Keep this mode disabled by default because a shorter queue can increase empty refills.

Phigros 4.2.0 build 5, client network. The device reported a 480-frame minimum and default at 48 kHz. Before queue tuning, av-20261223T215118+0800 averaged 13.92 ms of padding at writes with 5 empty refills in 1,638 writes. Tuned run av-20261223T215458+0800 averaged 13.308 ms with 10 in 1,564. These are queue observations only. All 512,701 frames were silent despite matching WASAPI counts and advancing clocks. The new report distinguishes those outcomes. The process exited 0 and the regression exited 1 with a solid frame, missing compiler service, failed pipeline and silence.

## 2026-12-23T22:09:43.1195093+08:00 — Draw precompiled iOS Metal functions through the shared Vulkan backend

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

The Windows host now scopes library, function and pipeline handles to a client. The plug-in reports the function stage from metallib metadata, validates the actual vertex attributes and snapshots inline arguments, viewport and scissor at each draw. The shared Rust bridge loads the BGRA8 destination, draws and reads back synchronously. Support is limited to simple single-target passes with inline data at slot zero. Each draw still transfers the full target. Runtime MSL compilation remains unavailable.

Both GPU tests passed. Probe draw-20261223T220551 checked all 703 pixels after overlapping draws using the pinned render_small and render_flat libraries. Invalid formats, active vertex attributes and missing function names were rejected. Module, audio, five display and 17 lifecycle tests passed. UIKit dequeue to submission measured median 19.430 ms and P95 31.911 ms over 20 events, excluding host input and scanout.

Phigros 4.2.0 build 5 with client networking in av-20261223T220604+0800 exited 0 but failed media regression. Its solid 1280x720 capture differed from four sampled 720x1280 presentations. Twelve sampled source requests, no sampled binary requests, zero successful sampled pipelines and 553,559 silent frames. The resource provider also reported an invalid path.

## 2026-12-23T22:12:37.1870015+08:00 — Isolate Metal drawable capture from UIKit submissions

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Tag Metal drawable submissions separately and add --metal-frames-only for scripted capture. Count only selected submissions and match the final image to its host-reported sequence and dimensions. Desktop presentation and default frame scripts still accept all sources.

Both GPU tests and all 26 launcher tests passed. Phigros 4.2.0 build 5 with client networking, av-20261223T221134+0800, reached Metal drawable 9 after eight waits. All 921,600 RGB pixels in the 720x1280 capture were black. Both audio streams submitted only silence (138,261 and 444,544 frames). The process exited 0 and the media regression correctly exited 1. Runtime compilation and pipeline creation still failed.

## 2026-12-23T22:29:07.0024502+08:00 — Compile Metal source in the translated iOS guest and draw through Vulkan

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Resolve the firmware GPUCompiler 32023 ABI once, load the frontend before its lazy lookup, and keep compiler and LLVM context ownership local to each request. Compile bounded source, version, math options and macro definitions to in-memory MTLB. Feed the result through the existing library and pipeline path. The initial in-memory headers provide native vector aliases only. Other firmware without this ABI keeps the system path.

Strict builds and both GPU tests passed. The probe rejects a syntax error and checks a macro-dependent vertex/fragment library, both function stages, two scissored draws and every pixel alongside precompiled inputs. Phigros 4.2.0 build 5 with client networking in av-20261223T222726+0800 reached drawable 9 but failed the media regression. Requests now reach the frontend with Metal 4.0 and four macros. The missing metal_texture header blocks compilation. The capture was solid and all 123507 and 405760 submitted audio frames were silent.

## 2026-12-23T22:38:49.0271418+08:00 — Phase 5B iOS — compile texture sampling and specialize Metal functions

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

The guest now supplies native sample-only texture2d and floating-point math overloads, accepts a single counted trailing NUL and rejects embedded NULs. The optional plugin snapshots indexed function constants through the firmware accessors. The shared WSM Vulkan bridge validates record lengths, indices, data types and padding and forwards typed values to reims. Named values are rejected until name lookup is supported. Rebuild the bridge DLL and guest plugin together.

The release DLL build and both strict guest GPU tests passed. Six draws cover the precompiled fixture and both values of a bool specialization, including a channel swap checked at every pixel after resetting the original constants. Float and half texture functions compiled and loaded. Texture sampling during a draw is still untested.

Phigros 4.2.0 build 5, network client, av-20261223T223733+0800. Indexed specialization succeeded and restored normal shutdown after a missing selector crash. Nine binary requests were sampled. The ninth 720x1280 drawable was solid and the 24/48 kHz streams submitted 131154/616704 silent frames. The integration gate correctly failed. A color-write-disabled pipeline with D32S8 and vertex layout remains unsupported.

## 2026-12-23T23:06:36.0884963+08:00 — Phase 5B iOS — sampled fragment draws on Vulkan

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

The guest compiler now provides fixed-width types, ties-to-even rounding and native fragment discard. The plugin records sampler descriptors and captures the binding per draw while reading texture data at execution. WSM creates indexed textures because a views-only allocation cannot be bound directly. The initial transport supports a single matching fragment texture and sampler slot, one 2D RGBA8 or BGRA8 level, within the command size limit.

Release bridge, strict guest build and both GPU tests passed. Ten drawn triangles exercised specialization, discard and repeat versus clamp at the same coordinates. Full pixel comparison verified the pre-commit texel update and sampler lifetime. Phigros 4.2.0 build 5 with client networking in av-20261223T230530+0800 bound a 4x4 RGBA texture and exited normally after drawable 9. The media check failed with a solid capture, zero successful pipelines and zero nonzero frames across 132114 and 438880 submitted frames. Vertex layouts, blending and D32S8 pipelines remain to be connected. The bundle provider also reported an invalid path.

## 2026-12-23T23:11:50.8046046+08:00 — Phase 5B iOS — Metal pipeline descriptors and indexed stage bindings

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

WSM now handles vertex strides, attribute offsets, color masks, blending and D32 or D32S8 pipeline formats. Draws carry per-stage slots in order. Inline bytes are snapshotted immediately. Buffer storage is read under its resource lock at submission so updates before commit apply. Legacy requests retain the original slot-zero decoding.

Release WSM build and both strict guest GPU tests passed with 12 draws. The new regression used attribute 3 from slot 2 and offset changes on fragment slot 27. It compared additive blending, overlapping scissors and preserved blue and alpha for every pixel. Real Phigros 4.2.0 build 5 with client networking in av-20261223T230944+0800 created its first Vulkan pipeline and bound a 32-byte fragment buffer at slot 27. It then encountered an unimplemented depth stencil state selector and exited 125 before presentation.

## 2026-12-23T23:26:06.9885620+08:00 — iOS indexed rasterization and persistent Vulkan depth and stencil

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Added versioned drawing with deferred 16-bit and 32-bit index reads, instancing, raster and depth/stencil state and ranged bindings. Keep the depth and stencil planes resident across draws and synchronize dirty planes on demand. The original draw formats remain readable.

Rebuilt the x64 host, release WSM bridge and strict ARM64 guest tests. Both GPU tests passed including 14 successful draws. The overlapping indexed geometry test checks every color, depth and stencil value, nonzero index offsets and signed base vertex. Phigros 4.2.0 build 5 now passes the previous selector exceptions. Runs av-20261223T232333+0800 and av-20261223T232421+0800 exited normally at drawable 9 and 37. Both captures were solid. The latter submitted 124914 and 819680 silent audio frames. The resource provider still reported an invalid bundle path. Game acceptance remains open.

## 2026-12-23T23:32:01.5141236+08:00 — Stage private color uploads for iOS Metal sampling

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Keep a checked copy of replaceRegion color uploads in the private staging image for later sampling. Direct getBytes reads remain unavailable. The GPU regression now overwrites the original input before submission and checks both sampling and read isolation. Both GPU tests passed with strict ARM64 builds before and after removing temporary pixel probes.

Phigros 4.2.0 build 5 on client networking showed the Pigeon Games and TapTap splash at drawable 9 with 5195 nonblack pixels in av-20261223T232854+0800. With probes removed, av-20261223T233056+0800 exited normally at drawable 121 and submitted 109056 nonzero frames at 48 kHz. That capture was black, a later render pipeline failed and the resource provider still reported an invalid path. Physical audio output and playability are unverified.

## 2026-12-23T23:37:20.2265402+08:00 — Support RGBA8 offscreen render pipelines in Application Mode

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Carry the color format in the pipeline description, retain compatibility with the original BGRA descriptor and include the format in the Vulkan target cache key. Check pipeline and target compatibility. Swizzle only the clear value for the existing BGRA clear transport. Check RGBA8 blending and masked writes between equal-size BGRA8 passes.

Release WSM and strict guest builds passed both GPU tests. Phigros 4.2.0 build 5 requested RGBA8 in av-20261223T233308+0800 for UI, shadow and blur passes. With the fix, av-20261223T233552+0800 no longer reported pipeline creation failures and recorded 136393 nonzero frames at 48 kHz. Drawable 121 was still black. The resource provider exception persisted.

## 2026-12-23T23:40:41.3514253+08:00 — Render alpha-only Metal samples and verify the Phigros title screen

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Preserve one byte per A8 texel on the wire and expand to zero RGB plus the sampled alpha on the Vulkan host. Bound rejected binding and command diagnostics separately. This resolves a rejected 256 by 256 alpha texture that invalidated the entire UI command buffer. The pixel test covers both addresses with different alpha values and private storage.

Both GPU regressions passed including 16 draws. Real Phigros 4.2.0 build 5 in av-20261223T233912+0800 passed the audio and Metal gate at drawable 121. Verified the rendered title and Touch to start prompt visually. The 48 kHz stream had 582860 nonzero frames, 13.53 ms mean padding and 131 empty-before-refill events. The app still logged a bundle provider exception. This test does not measure physical latency or confirm gameplay.

## 2026-12-23T23:50:00.8452494+08:00 — Phase 5B iOS Metal sampled texture residency and mip chains

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Separate immutable sampled textures from draw arguments so a 1408x1880 RGBA image and two large stage buffers can be submitted without raising the 16 MiB message budget. Upload complete validated 2D mip chains once per version, keep sampler state per draw, and release cached copies on upload, blit, purge, rendering and destruction. The WSM Vulkan bridge still accepts legacy inline draws.

Built x64 iuwp and release wsm_reims, then rebuilt the guest with strict warnings. Both GPU tests passed. Three submissions selected mip 0, mip 1 and a replacement mip 1 with exact pixels and two uploads. Phigros 4.2.0 build 5, 720x1280 drawable, client network, low latency requested, tap at (0.5,0.605) after 120 frames. The previous black capture with rejected encoders changed to a purple screen with overlapping central text at drawables 143 and 203. Local runs av-20261223T234607+0800 and av-20261223T234748+0800 exited 0 with no sampled draw rejections. The longer run submitted 4,711,480 frames including 3,097,289 nonzero, 226 empty-before-refill observations in 19,768 writes. Gameplay and physical latency remain unverified.

## 2026-12-23T23:56:03.0420270+08:00 — Phase 5B iOS large sampled textures

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Keep the 16 MiB per-message budget and stream larger 2D mip chains into a typed, client-local upload. Check the byte count, order, remaining length and pending budget. Publish a sampleable object only after Vulkan receives every level. A failed transfer releases the pending handle. This addresses the 2720x1880 RGBA8 sample that rejected an entire render pass in Phigros 4.2.0 build 5.

The release bridge and strict guest builds succeeded. All three GPU tests passed including a 20 MiB two-level image with a second-chunk pixel check, malformed offsets and lengths, cancellation, retry and duplicate completion. Compared av-20261223T235048+0800 with av-20261223T235333+0800 on a 720x1280 panel with a 1280x720 drawable, client networking and low-latency audio. After 120 frames, tap (0.5,0.605) and 38 further frames, the latter exited 0 without the rejected samples. The purple background and overlapping labels remain visible. The game submitted 3,597,376 audio frames including 2,000,073 nonzero frames. This does not verify gameplay or physical audio timing.

## 2026-12-24T00:02:03.7468831+08:00 — Phase 5B iOS pass-local stage buffers and capture timing

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Snapshot large Metal buffer ranges at pass execution, after preceding blits. Reuse one typed Vulkan allocation for overlapping stage bindings while preserving offsets relative to the smallest bound offset. Release on both success and failure. Keep small payloads inline and decode legacy draws. Record monotonic timestamps after capture writes for reproducible comparisons.

Built the x64 host, release bridge and strict guest. Three GPU tests passed, including distinct colors from two offsets with 8,176 bytes transferred for 16,336 bytes of bindings. Phigros 4.2.0 build 5 ran with client networking, low-latency audio, 720x1280 panel and 1280x720 drawable. Compared av-20261223T235718+0800 and av-20261224T000007+0800 with the same tap at (0.5,0.605) on drawable 121. The first 32 sampled passes uploaded 268,397,056 of 545,158,528 requested bytes. Over 160 intervals the capture span fell from 72.579 to 35.622 seconds. For the last 40 intervals median fell from 651.866 to 245.494 ms and nearest-rank P95 from 827.181 to 288.083 ms. These two traced runs include BMP writes and do not measure physical input or scanout latency. Both reached drawable 161 with overlapping labels. The 48 kHz stream still had 225 empty-before-refill observations in 5,179 writes versus 190 in 15,012. Audio continuity needs work.

## 2026-12-24T00:06:23.0925440+08:00 — Phase 5B iOS batched Vulkan draws

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Submit up to 128 bounded draw records per color upload and readback. The bridge validates the full batch before queue submission and retains per-draw pipeline, attachment and sampler state. Use the legacy single draw when a batch would exceed the message budget. Keep individual render encoders for independent binding state.

The strict guest and release bridge builds passed. All four GPU regressions passed, including a 129-draw split with two color regions and changed buffer offset, and invalid batch lengths and counts with unchanged output. Phigros 4.2.0 build 5, client network and low latency, tap (0.5,0.605) on drawable 121, 720x1280 panel and 1280x720 drawable. Compared av-20261224T000007+0800 and av-20261224T000431+0800. The first 24 sampled batches contained 5 or 6 draws each. Capture span fell from 35.622 to 30.971 s over 160 intervals, with post-tap median 193.629 ms and nearest-rank P95 231.152 ms. The trace includes capture I/O. The 48 kHz stream reported 449,426 nonzero frames with 203 empty queues before 5,010 writes. The overlapping labels and resource provider error remain unresolved.

## 2026-12-24T00:16:17.9453456+08:00 — Phase 5B iOS fragment textures and Metal selection

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Implement scalar and per-lane select overloads. Query the compiled Vulkan pipeline for the active fragment texture slots, so stale bindings left by a pipeline change cannot invalidate a pass. Snapshot each active texture and sampler in slot order and validate the sequence while retaining legacy inline image support. Reject reads of the active render target. Compile the shared test shaders once to keep the original guest instruction budget.

Built the x64 host, release bridge and strict guest. All four GPU tests passed including sparse slots 0 and 3, independently selected colors, sampler changes and active versus idle feedback hazards. Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, tap (0.5,0.605) on drawable 121. In av-20261224T001450+0800 the process exited 0 at drawable 161. No sampled draw rejection or compiler error remained. The background changed from purple to a shaded scene with overlapping labels. A resource provider exception remains. Post-tap capture median 190.422 ms and P95 228.980 ms include disk writes. The 48 kHz stream submitted 1,118,592 frames, 371,951 nonzero, with 203 empty-before-refill observations in 4,785 writes. Gameplay and physical latency remain unverified.

## 2026-12-24 12:56:31 +08:00 PrismOS 分支审查梳理

- 新增 docs/prismos-review.md，收敛 PrismOS 的 IPC 实验设计、赛题约束、源码边界、验收断言和已知限制。
- 新增 docs/prismos/branches.csv、files.csv、changes.csv，覆盖 14 个远端分支的快照、逐路径版本和共同祖先差异。
- 新增 docs/prismos/verify.ps1，从本地 Git 对象核对快照清单和差异，便于离线复查。
- 思路是将接收失败限定在本次权利授予的补偿，保留已提交发送与已出队事实；同时区分逐文件摘要、补充笔记、分支差异和版本比较，避免夸大审查深度。
- 来源许可线索只做提示，未解析项仍标为 unresolved；分发代码前需逐项确认上游许可。
- 验证采用 PowerShell 7 离线清单核对与 git diff --check，不运行项目构建或测试。

## 2026-12-25T01:04:58.9163548+08:00 — Phase 5B iOS GPU-resident color render targets

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Keep single-level 2D RGBA8 and BGRA8 render targets GPU-resident across render passes and fragment samples via the new IuwpDrawResident (op 12) bridge command. Extend IuwpAttachment (op 6) to allocate indexed private color textures (usage 5) and IuwpReadAspect/IuwpWriteAspect (ops 7/8) to transfer color data lazily on CPU access, partial overwrite, or final drawable presentation. Reuse one RtQueue and growable upload/readback staging buffers per Client, and preserve logical RGBA clear colors for resident clears. Guard depth/stencil locking in submitResident: so clear-only passes with attached depth/stencil textures do not dereference a null DrawItem raster pointer. Legacy op 4 and wsm_reims_clear_bgra_v1 remain intact.

Built wsm_reims.dll, x64 iuwp.exe, strict iUWPGPU.bundle and metalpass. All 5 tests in iNT/tests/gpu.py passed in 5.085 s, including resident RGBA8/BGRA8 clear-only passes (with depth/stencil), direct offscreen sampling without readback, feedback hazard rejection, partial replaceRegion: preservation, blit readback, and invalid IuwpDrawResident arguments.

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, tap (0.5,0.605) on drawable 121. Compared av-20261224T001450+0800 and av-20261225T010327+0800 (exit 0 at drawable 161, zero rejections). Target recreate/readback log lines fell from 1,736 to 1 (initial 1x1 probe) and sampled uploads in the bounded trace fell from 24 to 12. Over 160 intervals span fell from 29,845.363 to 27,734.094 ms (median 130.050 to 123.982 ms, P95 240.986 to 219.277 ms); post-tap [121..161] span fell from 9,756.463 to 8,584.176 ms (median 190.422 to 170.431 ms, P95 228.980 to 187.975 ms). Frame intervals include synchronous BMP capture writes. The 48 kHz stream submitted 1,129,272 frames (387,017 nonzero) with 211 empty-before-refill observations in 4,833 writes (mean_padding_frames=585.75, target=1056). Overlapping central labels and the C9SecretAssetBundleProvider exception remain for the next steps.

## 2026-12-25T13:42:02.3039798+08:00 — Phase 5B iOS Application Mode hardware identity

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Expose the mounted iPhone OS sysctl hardware identity (`hw.machine`, `hw.model`, `hw.target`, `hw.product`, `hw.targettype`) and read-only `kern.osproductversion` in Application Mode when `/System/Library/CoreServices/SystemVersion.plist` unambiguously identifies `ProductName` as `iPhone OS`. Leave System Mode's `bootTrust`, `bootStatusPlatform`, `matchesSystemLaunchProfile()`, `ports.enableIOKit(...)`, `jetsam`, `lockdown_mode_state_public`, `hw.mempath`, and writable `kern.osproductversion` behavior unchanged, and keep `hw.machine` as `arm64` when no verified iPhone OS `SystemVersion.plist` is mounted or when duplicate keys appear. Also reverted the temporary `WSM_DUMP_PASS` logging in `wsm/crates/wsm-vgpu/bridge/draw.rs` and rebuilt `wsm_reims.dll`.

Previously, Application Mode reported `hw.machine = "arm64"` and returned `ENOENT` for `hw.product`/`hw.target`, causing Unity's iOS DPI lookup to return `Screen.dpi = 0`, which drove Phigros's `PopupAdapter` on `level2` `ContentCanvas` to clamp `Canvas.scaleFactor` to `0.0001f` and collapse the Privacy Policy `MsgBox` text into an overlapping center cluster.

Rebuilt `wsm_reims.dll`, x64 `iNT/build/iuwp.exe`, and `iNT/build/sysctl`. All 39 tests in `iNT/tests/runtime.py` passed (6.841 s), all 5 tests in `iNT/tests/gpu.py` passed (6.405 s), and both `SystemRoot.test_sysctl_with_pac` and the new `SystemRoot.test_sysctl_iphone_firmware_profile` passed in `iNT/tests/cache.py` (0.160 s). Note: 16 `Cache`/`Media` tests in `iNT/tests/cache.py` failed with pre-existing `unavailable cached library: /usr/lib/libSystem.B.dylib` due to `iNT/build/cache` (built 2026-12-23) linking `/usr/lib/libSystem.B.dylib` against the synthetic cache.

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, tap `(0.5,0.605)` on drawable 121. In `av-20261225T134056+0800` (exit 0 at drawable 161, zero draw rejections/compile errors), `hw.machine`, `hw.product`, `hw.target`, `kern.osversion`, and `kern.osproductversion` all returned `0`. Visual inspection of `frame.png` confirms the full-scale angled Privacy Policy dialog renders cleanly with title, body text, cyan link, `Decline & Exit`, and `Accept` buttons. Over 160 intervals span was 29,629.661 ms (median 138.719 ms, P95 245.428 ms); post-tap `[121..161]` span was 9,280.499 ms (median 183.736 ms, P95 245.428 ms), including synchronous BMP capture writes. The bounded stage trace still logged 268,397,056 bytes uploaded across 32 passes (545,158,528 requested). The 48 kHz WASAPI stream submitted 1,167,896 frames (385,219 nonzero) with 209 `empty_before_refill` observations in 4,987 writes (`mean_padding_frames=597.84`, `target=1056`). Next: eliminate per-pass stage buffer allocation/upload thrashing.

## 2026-12-25T13:47:18.8547101+08:00 — Phase 5B iOS reusable host IPC buffer and persistent stage buffers

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Eliminate per-pass 4 MiB host IPC and Vulkan stage buffer allocation/free churn:
- Reuse a growable `gpuData` `std::vector<uint8_t>` on `KernelMessages` in `iNT/src/ipc/mig.hpp` instead of allocating on every `IUWP_GPU_COMMAND`.
- Extend `IuwpStageBuffer` (`op == 10`) in `wsm/crates/wsm-vgpu/bridge/draw.rs` to update an existing `Object::StageBuffer` in place at offset `b` when `a != 0` (bypassing the 4,096-object creation cap since no new handle is allocated). All draws execute synchronously before returning, so the GPU is idle during the update.
- Persist `stageHandle`/`stageLength`/`stageEpoch` on `IUWPGPUBuffer` in `iNT/src/guest/metal.m` (released in `dealloc`) for buffers `<= IUWP_GPU_LIBRARY_LIMIT`, deduplicate uploads across consecutive render passes within one `commit` epoch via `executeWithEpoch:`, invalidate `stageEpoch` on `IUWPGPUBlit` writes to a buffer, keep temporary pass-local uploads for buffers `> IUWP_GPU_LIBRARY_LIMIT`, and compute buffer offsets against `uploadOffset`.

Rebuilt `wsm_reims.dll`, x64 `iNT/build/iuwp.exe`, strict `iUWPGPU.bundle` (`-Wall -Wextra -Werror`), and strict `metalpass`. All 6 tests in `iNT/tests/gpu.py` passed in 5.558 s, including the new `stageReuse` guest test (multi-pass reuse within one commit, blit-between-passes invalidation, and cross-commit CPU mutation) and `test_invalid_stage_buffer_updates` (unknown handle, nonzero creation offset, non-StageBuffer handle, empty/OOB update rejections, valid in-place handle reuse). Updated the expected `metalpass` variant 4 uploaded size from `8176` to `8192` bytes for full-buffer persistence.

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, tap `(0.5,0.605)` on drawable 121. Compared `av-20261225T134056+0800` and `av-20261225T134402+0800` (exit 0 at drawable 161, zero draw rejections/compile errors):
- `[1..161]` span: 29,629.661 → 14,367.857 ms (2.06× faster); median 138.719 → 62.519 ms; P95 245.428 → 117.303 ms.
- `[121..161]` post-tap span: 9,280.499 → 4,560.020 ms (2.04× faster); median 183.736 → 75.071 ms; P95 245.428 → 114.194 ms.
- Bounded stage trace (32 passes): requested 545,158,528 unchanged; uploaded 268,397,056 → 75,497,472 bytes (3.55× reduction).
- Audio: 24 kHz WASAPI `empty_before_refill` 1 → 0 (515 writes); 48 kHz WASAPI `empty_before_refill` 209 → 115 in 3,929 writes (`submitted=926,176`, `nonzero=121,801`, `mean_padding_frames=586.75`).

Because `d=1..121` dropped from 20.35 s to 9.81 s, the tap on drawable 121 landed before intro fade-in completed. A delayed-tap verification run (`av-20261225T134622+0800`, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 50`, exit 0, 293 drawables in 26,372.926 ms, median 68.817 ms, P95 102.017 ms, zero rejections) visually confirmed the full-scale Privacy Policy `MsgBox` renders identically and cleanly. Its 48 kHz WASAPI stream submitted 1,435,128 frames (563,136 nonzero) with 214 `empty_before_refill` observations in 6,109 writes (`mean_padding_frames=594.19`, `target=1056`). Next: add adaptive WASAPI shared buffer headroom and advance past the Privacy Policy dialog.

## 2026-12-25T17:42:27.3377637+08:00 — Phase 5B iOS adaptive WASAPI shared buffer headroom

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Request a 100 ms shared ring buffer (`REFERENCE_TIME = 1'000'000`) on the non-`IAudioClient3` `Initialize(...)` path in `iNT/src/windows/audio.hpp` while preserving the low initial target (`period + min(capacity - period, period / 2)` = 720 frames / 15 ms at 48 kHz when `IUWP_AUDIO_LOW_LATENCY=1`). Step `target` up by one full engine period on underrun (`empty_before_refill`) instead of `period / 4`, keeping the gentle `period / 4` recovery after each clean second.

Rebuilt x64 `iNT/build/iuwp.exe`. All tests in `iNT/tests/audio.py` passed (`2 tests in 5.785 s`, `capacity=4800` frames at 48 kHz, `test_remoteio` modes 0/1/switch, `test_pcm` low_latency=0 and 1).

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 50` (`av-20261225T174001+0800`, exit 0, 293 drawables in 31,555.059 ms, median 84.411 ms, P95 111.806 ms, zero draw rejections/compile errors):
- 24 kHz WASAPI: `capacity=2400`, `empty_before_refill=0` across 551 writes (`134,913` frames, `0` nonzero).
- 48 kHz WASAPI: `capacity=4800`, `initialTarget=720`, adapted `target=2880`, `empty_before_refill` fell from `214` (in `av-20261225T134622+0800`) to `13` (16.5× reduction) across 7,654 writes (`1,833,656` frames, `850,069` nonzero, `mean_padding_frames=2006.24`).

A follow-up two-tap capture (`av-20261225T174113+0800`, adding `--tap 0.756,0.810 --wait-frames 80` on `Accept`) dismissed the Privacy Policy dialog back to the title screen (`301` drawables, 48 kHz `empty_before_refill=15` in 8,207 writes, `target=4080`) and then hit an ARM64 `brk` trap at `0x18054145c` (`0xd4360020`, `LR 0x18054135c`) immediately after `psynch_rw_rdlock[306]` returned `errno 0x4e` (`ENOSYS`). Next: implement `psynch_rw_*` syscalls and continue advancing past the Privacy Policy dialog.

## 2026-12-25T17:53:18.6172894+08:00 — Phase 5B iOS Darwin psynch_rw lock syscalls

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Implement private Darwin `psynch_rw_rdlock` (306), `psynch_rw_wrlock` (307), and `psynch_rw_unlock` (308) in `iNT/src/darwin/ulock.hpp` and wire them (along with `psynch_rw_longrdlock` 297 and `psynch_rw_yieldwrlock` 298 returning `ESRCH`) in `iNT/src/darwin/process.hpp`. Follows XNU `libpthread/kern/kern_synch.c` semantics: sorted sequence queues, `PTHRW_RWL_INIT` reset handling, reader overlap guard (`PTH_RWL_MBIT`), preposted unlock/lock handoff, bounded 4,096-entry map retaining idle sequence state until eviction, and `uint32_t` truncation of ARM64 syscall arguments. Previously, `psynch_rw_rdlock[306]` returned `ENOSYS` (`0x4e`), causing `libsystem_pthread` to trap in `_pthread_rwlock_lock_slow` (`0x18054145c`).

Added `iNT/tests/system/rwlock.c` (exercising writer-blocks-readers, reader-blocks-writer-and-trailing-reader, and a 4-worker × 40-op contended stress loop), wired it into `iNT/build.ps1`, `iNT/tests/ld64.py`, and `iNT/tests/system/dispatch.tbd`, and added `Firmware.test_pthread_rwlock` in `iNT/tests/firmware.py`.

Rebuilt x64 `iNT/build/iuwp.exe` and `iNT/build/rwlock`. All 39 tests in `iNT/tests/runtime.py` passed (7.217 s), and `Firmware.test_firstfit_mutex`, `Firmware.test_pthread_condition`, and `Firmware.test_pthread_rwlock` passed (3 tests in 0.586 s).

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 50 --tap 0.756,0.810 --wait-frames 80` (`av-20261225T175159+0800`). Phigros cleared the `0x18054145c` rwlock trap, accepted the Privacy Policy dialog, and proceeded into TapTap SDK initialization (`TDSCommonService initTrackWithConfig`, `setXUA`, `TDSLoginService initWithClientID`, `TapSdkCore started`, `TapAntiAddictionService init`), reaching 253 drawables with 12 `empty_before_refill` observations across 5,936 writes at 48 kHz (`target=3600`, `1,422,256` frames submitted). It then hit a new `abort()` trap on `thread=62` at `0x18959fa54` (`libsystem_c.dylib+0x79a54`, `0xd4200020`, `frame[1..6]` in `0x2cf406d9c`..`0x2cf4188bc` / `TapSdkCore`). Next: investigate the `thread=62` `TapSdkCore` `abort()` and continue past SDK init toward the main menu.

## 2026-12-25T17:59:27.2311203+08:00 — Phase 5B iOS kqueue pipe filters (Phigros reaches Gameplay Calibration)

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Enable classic `kqueue`/`kevent` `EVFILT_READ` and `EVFILT_WRITE` filters on anonymous pipe descriptors in `iNT/src/vfs/legacy_queue.hpp`:
- In `LegacyQueue::submit`, accept stream descriptors including pipes (previously `p.files.socket(e.ident)` rejected pipes with `ENOTSUP`), and return `EINVAL` for mismatched directions (`EVFILT_WRITE` on read end or `EVFILT_READ` on write end).
- In `LegacyQueue::collect`, poll `p.files.stream(event.ident)` so buffered data and `EV_EOF` are reported for pipes.

Previously, `TapSdkCore`'s Boost.Asio reactor called `kevent[363]` on its wakeup pipe and received `ENOTSUP` (`0x2d` / 45), throwing an uncaught `boost::system::system_error` that called `abort()` on `thread=62`.

Extended `iNT/tests/guest/pipe.c` with `kqueue` (362) and `kevent` (363) coverage verifying mismatched-direction `EINVAL`, `EV_CLEAR` edge-triggered write/read notifications, byte count reporting, and `EV_EOF` after closing the write end.

Rebuilt x64 `iNT/build/iuwp.exe` and `iNT/build/pipe`. All 39 tests in `iNT/tests/runtime.py` passed (7.175 s), including `test_anonymous_pipe_with_network_off`.

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 50 --tap 0.756,0.810 --wait-frames 80` (`av-20261225T175806+0800`):
- **EXIT 0**, zero draw rejections/compile errors/exceptions, 72 successful `kevent[363]` calls, clean `TapSdkCore stopped` shutdown.
- **375 drawables** in 41,471.350 ms (median 70.493 ms, P95 118.960 ms), including synchronous BMP capture writes.
- Visual inspection of `frame.png` confirms Phigros advanced past the Privacy Policy dialog and TapTap SDK initialization into the live first-run **Gameplay / Calibration** screen (`Gameplay` / `Profile` / `Misc.` tabs, back arrow, `Chart Offset 0ms`, `Note Size`, `Background Dim`, `Enable Hitsound`, and the cyan judgement line + note preview).
- 24 kHz WASAPI: `empty_before_refill=0` across 469 writes (`114,753` frames).
- 48 kHz WASAPI: `2,248,712` frames submitted (`819,669` nonzero), `14` `empty_before_refill` observations across 9,389 writes (`mean_padding_frames=1690.24`, adapted `target=2280`).

## 2026-12-25T18:08:37.2075286+08:00 — Phase 5B iOS MTLTexture metadata getters (isFramebufferOnly)

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Implement standard read-only `MTLTexture`/`MTLResource` metadata getters on `IUWPGPUTexture` in `iNT/src/guest/metal.m` (`isFramebufferOnly`, `allowGPUOptimizedContents`, `isSparse`, `isAliasable`, `rootResource`, `parentTexture`, `parentRelativeLevel`, `parentRelativeSlice`, `buffer`, `bufferOffset`, `bufferBytesPerRow`, `cpuCacheMode`, `hazardTrackingMode`, `resourceOptions`, `iosurface`, `iosurfacePlane`). Propagate `CAMetalLayer.framebufferOnly` into drawable textures in `acquireDrawable`, setting `usage` to `renderTarget` when `framebufferOnly` is true or `renderTarget | shaderRead` otherwise. Previously, exiting the Gameplay / Calibration screen raised `NSInvalidArgumentException: -[IUWPGPUTexture isFramebufferOnly]: unrecognized selector` at drawable 377 (`av-20261225T180353+0800`).

Extended `iNT/tests/system/metalpass.m` to assert `isFramebufferOnly`, `allowGPUOptimizedContents`, `isSparse`, `parentTexture`, and `resourceOptions` on regular textures and `CAMetalLayer` drawables (`framebufferOnly = 0` and `1`). Rebuilt strict `iUWPGPU.bundle` (`-Wall -Wextra -Werror`) and strict `metalpass`; all 6 tests in `iNT/tests/gpu.py` passed in 4.874 s.

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 60 --tap 0.057,0.060 --wait-frames 100` (`av-20261225T180700+0800`): Privacy Policy persisted across runs (single tap on `Touch to start` opened Calibration directly), exited `0` at drawable `405` (`46,701.649 ms`, median `71.925 ms`, P95 `147.616 ms`, zero rejections/exceptions), clearing `d=384` (`Loaded Objects now: 3374`). Audio: 24 kHz `empty_before_refill=0` in 461 writes; 48 kHz `empty_before_refill=15` in 10,143 writes (`2,428,936` frames, `target=2280`). Next: wait longer post-back-arrow to capture the loaded live chart / menu screen.

## 2026-12-25T18:20:58.7636318+08:00 — Phase 5B iOS zero-guest-copy resident Metal presentation

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Add `IUWP_PRESENT_METAL_RESIDENT` (MIG ID 24) and `iuwp_submit_metal_resident(handle, width, height)` across `iNT/src/guest/present.h`, `iNT/src/guest/present.c`, `iNT/src/ipc/mig.hpp`, and `iNT/src/guest/metal.m` to eliminate the redundant guest-RAM readback and 3.6 MiB guest→host pixel copy on resident `CAMetalLayer` drawables:
- `iuwp_submit_metal_resident` packs the GPU attachment handle in the `stride` slot with `address = 0` and `format = IUWP_BGRA_PREMULTIPLIED`.
- `KernelMessages::submit` validates the 56-byte message, NDR header, `gpuCommand`, zero `address`, nonzero `handle`, format, and dimensions, then reads the color aspect directly into host `Frame::bgra` via `IuwpReadAspect` and presents with `metalDrawable = true` while clearing `retained` and consuming `stagedCaret`.
- `-[IUWPGPUDrawable submit]` selects `iuwp_submit_metal_resident` when `isResidentColor(_texture) && _texture.pixelFormat == bgra8 && _texture->attachment && (_texture->dirty & colorAspect)`, leaving `dirty & colorAspect` set so subsequent CPU readbacks (`getBytes:`) still synchronize accurately, and falls back to `syncColor` + `iuwp_submit_metal` otherwise.

Extended `iNT/tests/system/metalpass.m` to present a clear-only `framebufferOnly = 1` `CAMetalLayer` drawable (verifying `matches([fbDrawable texture], expected[1])` afterward) before the existing red+cyan-blit frame, and removed the redundant manual `[fbDrawable release]` on the autoreleased drawable. Updated `iNT/tests/gpu.py` to pass `--wait-frames 1` for `metalpass` and assert `mig=24`, `iUWPGPU present 37x19 resident=1 status=0`, and `mig=23`.

Rebuilt `submit.o`, `iuwp.exe`, `iUWPUIKit.dylib`, `iUWPGPU.bundle`, and `metalpass` (strict `-Wall -Wextra -Werror`). All 6 tests in `iNT/tests/gpu.py` passed in 4.773 s.

Phigros 4.2.0 build 5, client network, low latency, 720x1280 panel, 1280x720 drawable, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 60 --tap 0.057,0.060 --wait-frames 240 --trace` (`av-20261225T181909+0800` vs prior `av-20261225T180908+0800`):
- **EXIT 0**, **545 drawables**, `mig=24` = **545**, `mig=23` = **0** (100% resident presentation), zero draw rejections/exceptions.
- Overall `[1..545]` span: `53,852.248 ms` → `52,743.923 ms` (median `64.184 ms`, P95 `115.242 ms`).
- Live gameplay `[420..545]` span: `6,285.970 ms`, median **`61.583 ms` → `50.527 ms`** (**19.8 FPS**, 18.0% faster), P95 **`69.987 ms` → `56.167 ms`** (19.7% faster), including synchronous BMP capture writes.
- Visual inspection of `frame.png` (`1280×720`) confirms clean `Introduction EZ Lv.1` tutorial rendering (`"The score is at the top right corner"`, pause `||`, crisp judgement line, `0000000` score HUD).
- Audio: 24 kHz WASAPI `113,313` frames (`target=2400`, `clock_status=0`); 48 kHz WASAPI `2,717,896` frames submitted across `11,348` writes, `15` `empty_before_refill` observations (`mean_padding_frames=1562.61`, `target=1800`).

## 2026-12-25T18:22:51.3408677+08:00 — Phase 5B iOS 10-contact multi-touch support

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Extend the host pointer queue, Win32 pointer adapter, desktop window dispatcher, and guest `touch.m` delivery bridge from single-contact to **up to 10 simultaneous contacts** for rhythm-game chords and holds:
- `iNT/src/windows/pointer.hpp`: Replaced single `active` slot with `std::array<std::optional<IuwpPointer>, 10> contacts{}`; added `hasContact(id)`, `activeContacts()`, and locked helpers (`activeCount`, `findContact`, `freeSlot`, `clearContacts`). Reserved one release slot per active contact under backpressure across `pushAt`, `pushKey`, and `pushDocumentDrop`; blocked `wheel`/`swipe` whenever any contact is held; updated `BootPointerGate` to clear all contacts on route change.
- `iNT/src/windows/window_pointer.hpp`: Allowed non-primary secondary `WM_POINTERDOWN` touch contacts (requiring `IS_POINTER_INCONTACT_WPARAM(flags)` and rejecting duplicate active IDs, held mouse `1`, and canceled flags); checked `pointers.hasContact(id)` for updates, releases, and cancels.
- `iNT/src/windows/desktop.cpp`: `cancelContact()` cancels every active contact in `pointers.activeContacts()`; `pointer()` ends single-finger list preview when more than one contact is active; `mouse()` rejects `WM_LBUTTONDOWN` while any contact is active and checks `hasContact(1)` for move/up; `WM_CAPTURECHANGED` checks `hasContact(1)`.
- `iNT/third_party/ioswine/touch.m`: Replaced single `active` state with a 10-slot `slots[10]` table tracking per-pointer `UIWindow`, `UITouch`, `start`, and normalized position (preserving missed-press slot ownership until release). Each event emits one `IOHIDEventCreateDigitizerEvent` hand containing one `IOHIDEventCreateDigitizerFingerEvent` child per active slot (`index = i`, `identity = i + 2`), updates stationary touches without resetting location, sets `_setIsFirstTouchForView:` only when no other active slot targets the same view, attaches all active touches to `UIEvent` before `sendEvent:`, transitions `began`/`moved` to `stationary`, and cleans up ended/cancelled touches.
- `iNT/tests/pointer.cpp`: Updated duplicate/unknown-cancel assertions and added tests for 4 simultaneous contacts with non-LIFO release and per-ID move coalescing, the 10-contact limit and slot reuse, non-primary secondary finger delivery alongside primary in `windowPointer`, and per-contact release slot reservation under backpressure.

Rebuilt `pointer.exe`, `touch.o`, `iuwp.exe`, and `iUWPUIKit.dylib`. Verified:
- `iNT/build/pointer.exe`: **EXIT 0**.
- `iNT/tests/runtime.py`: **39/39 OK** (6.842 s).
- `iNT/tests/gpu.py`: **6/6 OK** (4.772 s).

## 2026-12-25T18:28:00.7366306+08:00 — Phase 5B Phigros 4.2.0 live gameplay hit verification (score 0025484)

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Orientation check (untraced, `--display 1280x720`, `av-20261225T182305+0800`, `EXIT 0` in `93.77 s`):
- Passing a landscape panel (`--display 1280x720`) caused UIKit to rotate Phigros into a portrait `720×1280` drawable. Visual inspection confirmed the cyan Tap note falling cleanly toward the white judgement line at `y ≈ 0.80` (score remained `0000000` because test taps were at `y = 0.5` before notes reached the line).
- `--display 720x1280` is the intended physical portrait panel size: UIKit rotates landscape-only apps such as Phigros into crisp native `1280×720` landscape drawables, and `desktop.cpp` fits/rescales the resizable `WS_OVERLAPPEDWINDOW` cleanly via `viewport()` and `mapPointer()`.

End-to-end live rhythm gameplay hit verification (untraced, `--display 720x1280 --metal-frames-only --instruction-limit 300000000000 --timeout-ms 300000`, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 60 --tap 0.057,0.060 --wait-frames 800` followed by 45 `--tap 0.5,0.80 --wait-frames 8` pairs, `av-20261225T182541+0800`):
- **EXIT 0**, elapsed **`112.31 s`** (~1,460 drawables including synchronous BMP writes), zero draw rejections, zero `NSInvalidArgumentException`, zero aborts/crashes.
- Visual inspection of `frame.png` (**`1280×720`** native landscape) confirms crisp `Introduction EZ Lv.1` live gameplay with the top-left progress bar advancing, pause `||` button, judgement line, and live score reaching **`0025484`** (up from `0000000`), proving end-to-end touch delivery, hit judgement, and scoring work cleanly.

## 2026-12-25T18:58:28.3385943+08:00 — Phase 5B iOS suppress blank UIKit snapshots over full-screen Metal layers

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Fix the ~0.56 s black-screen flicker reported during interactive `--window` playtesting (and the accompanying `cancelContact()` caused by aspect-ratio flipping between `1280×720` Metal frames and `720×1280` blank CoreGraphics snapshots):
- `iNT/third_party/ioswine/snapshot.m`: In `iuwp_paint_windows`, skip CoreGraphics software rasterization when a single `UIWindow` has no presented modal `UIViewController` and contains a visible, device-backed `CAMetalLayer` covering at least 90% of the window's bounds (comparing sorted min/max dimensions to handle 90° rotated landscape Metal layers cleanly).
- `iNT/src/windows/desktop.cpp`: Add `isBlankFrame` guard in the desktop loop to drop any stray all-black non-Metal frame arriving while a Metal drawable is displayed.
- `iNT/third_party/ioswine/touch.m` & `iNT/src/guest/uikit.m`: Export `iuwp_active_touch_count()` so releasing one finger in a multi-touch chord never clears `contact` while other fingers remain held.

Rebuilt `snapshot.o`, `touch.o`, `iuwp.exe`, and `iUWPUIKit.dylib`. Verified:
- `iNT/build/pointer.exe`: EXIT 0.
- `iNT/tests/runtime.py`: **39/39 OK**.
- `iNT/tests/gpu.py`: **6/6 OK**.
- Phigros 4.2.0 build 5 traced capture (`av-20261225T185634+0800`, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 60 --tap 0.057,0.060 --wait-frames 120 --trace`): **EXIT 0**, `mig=1` blank UIKit frames dropped from **64 → 0** (`mig=24` = **425**, `mig=23` = 0).

## 2026-12-25T19:00:56.9859405+08:00 — Phase 5B iOS fixed-size audio render blocks and 150 ms WASAPI headroom

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Fix severe audio crackling reported during interactive playtesting. A temporary 48 kHz PCM dump during Phigros gameplay (reverted before committing) showed the waveform itself had clean format, stereo balance, speed (`ratio=1.000`), DC offset (`+0.0003`), clipping (`0.002%`), and zero NaN/Inf — but two scheduling/framing bugs caused constant pops and dropouts:
1. `iNT/src/guest/audio.m` passed `n = min(room, limit)` to CoreAudio's render callback, producing **3,945 ragged writes** out of 10,356 (`224`, `192`, `160`, `128`, `8` frames instead of FMOD's expected `256` frames) and **±0.72 full-scale step discontinuities** at ragged boundaries (16 of 17 jumps > 0.25 were on ragged boundaries — 10× the interior rate).
2. `IUWP_AUDIO_LOW_LATENCY=1` started at `target = 720` frames (15 ms) while Unicorn single-threaded scheduling produced `755` write gaps > 15 ms and `256` gaps > 30 ms (max `65.15 ms`), oscillating continuously with 1 s decay and 15 underruns.

Changes:
- `iNT/src/guest/audio.m`: In `pump()`, wait `usleep(2000)` whenever `preferredSeconds > 0 && limit > 0 && limit <= u->capacity / 2 && (unsigned)room < limit` so `renderBlock` always receives exact `limit`-frame callbacks.
- `iNT/src/windows/audio.hpp`: Increase non-`IAudioClient3` `sharedBuffer` from 100 ms to **150 ms** (`7,200` frames at 48 kHz). When `IUWP_AUDIO_LOW_LATENCY=1`, enforce a 40 ms initial floor (`rate / 25` when capacity permits), step up by `period * 2` (+20 ms) on underrun, and require 10 clean seconds before decaying by `period / 4`.

Rebuilt `iuwp.exe` and `iUWPUIKit.dylib`. Verified:
- `iNT/tests/audio.py`: **2/2 OK** (5.946 s, `capacity=7200` at 48 kHz; 24 kHz exact 40×240, 48 kHz exact 20×480).
- `iNT/tests/runtime.py`: **39/39 OK** (7.290 s).
- `iNT/tests/gpu.py`: **6/6 OK** (5.724 s).
- Phigros 4.2.0 build 5 traced capture (`av-20261225T185932+0800`, default 150 ms buffer without `IUWP_AUDIO_LOW_LATENCY=1`):
  - **EXIT 0**, `mig=1` = **0**, `mig=24` = **425**, `mig=23` = **0**.
  - 24 kHz WASAPI: `123` writes × **exact `1,024` frames** = `125,952`, `empty_before_refill=0` (`target=3600`, `mean_padding_frames=2423.46`).
  - 48 kHz WASAPI: `11,106` writes × **exact `256` frames** = `2,843,136` (**zero ragged writes**), `empty_before_refill` fell **15 → 2** (`target=7200`, `mean_padding_frames=6524.11` = ~136 ms headroom).

## 2026-12-25T19:19:58.1526733+08:00 — Phase 5B wake-before-requeue scheduling and buffer-gated audio pacing

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991. Guest iPhone14,7 (d27ap), iOS 27.3 build 24C69, translated ARM64.

Fix severe comb-filtering / standing-wave audio distortion (and erratic `dspTime`-driven note-fall bursts) reported after expanding the WASAPI buffer to 150 ms. Traced analysis of `av-20261225T185932+0800` confirmed all guest clocks run at exact **1.000×** (`mach_absolute_time` = `24.0026–24.0046 MHz`, `CACurrentMediaTime` / `CADisplayLink` = `1.00×`), while `engines/ios/unicorn.cpp::schedule()` pushed `current` back onto `ready` **before** calling `collect()` (`pollWaits`). Because FMOD's CoreAudio render callback signals a semaphore to wake its mixer thread after reading each 256-frame block, `pump()` immediately re-ran ahead of the woken mixer thread in bursts up to 28 calls (`max_ahead = 23`; `1,526` times ahead by `> 3` blocks), wrapping FMOD's small ring buffer and repeating ~21.3 ms audio slices.

Changes:
- `engines/ios/unicorn.cpp`: Defer `ready.push_back(current)` until **after** `collect()` in `schedule()` so woken threads (semaphore, ulock, condvar, Mach IPC) run ahead of the signaller.
- `iNT/src/guest/audio.m`: In `pump()`, pace real-time callbacks with `usleep(1000)` only once at least 25% of the endpoint ring buffer is queued (`remaining <= u->capacity - u->capacity / 4`), so startup and low-buffer recovery fill immediately while steady-state playback stays in 1:1 lockstep with the producer mixer thread.

Phigros 4.2.0 build 5 traced comparison (default 150 ms buffer, `--wait-frames 240 --tap 0.5,0.605 --wait-frames 60 --tap 0.057,0.060 --wait-frames 120 --trace`):
| Config | `max_ahead` | `>1` | `>2` | `>3` | 48 kHz `empty_before_refill` | `mean_padding` | `ratio` |
|---|---:|---:|---:|---:|---:|---:|---:|
| Baseline (`e8c211b`) | 23 | 2,917 | 2,184 | 1,526 | 2 | 6,524.11 | — |
| `unicorn.cpp` yield only (`av-20261225T191539+0800`) | 18 | 105 | 65 | 40 | 1 | 6,524.08 | 1.002 |
| Yield + always `usleep(1000)` (`av-20261225T191322+0800`) | 1 | 0 | 0 | 0 | 26 | 6,016.45 | 0.997 |
| **Yield + gated `usleep(1000)` (`av-20261225T191746+0800`)** | **6** | **12** | **11** | **7** | **2** | **6,177.00** | **1.001** |

In `av-20261225T191746+0800` (**EXIT 0**, `mig=1` = **0**, `mig=24` = **424**, 24 kHz `empty_before_refill=0`): **10,578 / 10,590 (99.89%)** FMOD mixer semaphore signals ran in exact 1:1 lockstep (`ahead=1`), and all 12 `>1` events occurred in a single 29 ms dip (`t = 30.066..30.095 s`) — a **99.54%** reduction in `>3` wraps. All `10,589` 48 kHz writes were exact 256-frame blocks (`2,710,784` frames).

Regression suites: `audio.py` **2/2 OK**, `runtime.py` **39/39 OK**, `firmware.py` (`mutex`/`condition`/`rwlock`) **3/3 OK**, `gpu.py` **6/6 OK**.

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

## 2026-12-26 03:00:00 UTC+08:00 · Branch integration and archive cleanup

Merged `origin/codex/wsapple-modules` into `codex/ios-runtime-infra`, preserving the existing runtime scheduling and `mincore` behavior alongside the Phase 5A service, diagnostics, and tests. Replaced the VFS-to-loader dependency with a callback lookup and added an inbox regression test. Updated the native-memory test expectation to match the iPhone hardware profile. Validation passed: `iNT/build.ps1 -Test` (66 cache and system-root checks), `test.ps1 -Suite Quick`, all 57 Phase 5A Python tests, and `git diff --check`.

Kept `perf/wsapple-ios-system-boot` and `perf/wsapple-ios-system-gpu` open because both received recent commits and still need integration or end-to-end validation. The five `swarm-*` tips are superseded. Archive tags will preserve their exact tips before the remote branches are removed.

## 2026-12-26 03:02:00 UTC+08:00 · Remote branch cleanup completed

Merged `origin/codex/wsapple-modules` at `3e007ec` into `codex/ios-runtime-infra` with merge commit `daa0d9c`, then confirmed the integration branch tracks the pushed commit and the modules commit is its second parent. Archived and removed twelve merged or superseded remote branches: `codex/phase1`, `codex/phase5b-ios`, `codex/wsapple-core`, `codex/wsapple-modules`, `codex/wsapple-phase2`, `codex/wsapple-phase3`, `codex/wsapple-plan`, and the five `swarm-*` branches. Each original tip is retained by a pushed `archive/*-20261226` annotated tag.

The only remaining unmerged remote branches are `perf/wsapple-ios-system-boot` and `perf/wsapple-ios-system-gpu`; both remain open for integration and validation.


## 2026-12-26 03:20:47 UTC+08:00 · Move shared IPC and graphics into module directories

Moved the reusable IPC implementation from wsm/src into core/ipc/src, and moved the display and vGPU crates from wsm/crates into graphics/display and graphics/vgpu. Renamed the shared crate packages to wsapple-display and wsapple-vgpu, then updated workspace dependencies and WSM call sites. macOS and iOS platform entry points continue to consume the common module crate, with platform-specific API handling kept at the boundary.

Updated the vGPU build script and Phase 3 source exporter to use the module directories. Refreshed the Phase 3 lockfile and portable source manifest checks for the new package names and paths. Updated ARCHITECTURE.md to describe the moved modules and shared implementation scope.

Validation passed with cargo check --locked -p wsm, cargo test --locked -p wsapple-ipc --lib --no-run, cargo metadata --locked --no-deps --format-version 1, exported Phase 3 source generation plus locked metadata validation, and git diff --check. The IPC build reports two existing deprecation warnings for Atomic::fetch_update.

## 2026-12-26T12:34:07.0624171+08:00 — Phase 5B ARM64 wsm_reims.dll build support and CI workflow

Host LENOVO 21RK00A5CD, Intel Core Ultra 5 225H, Windows 11 Pro x64 build 26300, Intel Arc 130T driver 32.0.101.8991.

Fix the `graphics/vgpu/bridge/Cargo.toml` dependency paths left stale by commit `266354a` (`../../../target/...` → `../../../wsm/target/...`) and update `wsm/scripts/build-vgpu.ps1` to accept `-Toolchain` / `-Jobs`, auto-select `1.98.1-aarch64-pc-windows-msvc` on ARM64 hosts (or `1.98.1-x86_64-pc-windows-msvc` on x64), and discover both `ninja.exe` and `cmake.exe` via `vswhere` when missing from `PATH`.

Added `.github/workflows/build-vgpu-arm64.yml` targeting `windows-11-arm` to build `wsm_reims.dll` natively on ARM64 with Rust `1.98.1-aarch64-pc-windows-msvc`, verify PE machine `0xAA64` and all 5 exported `wsm_reims_*_v1` symbols, publish checksummed workflow artifacts, and optionally upload to a GitHub release tag.

Verified locally on x64: `pwsh -NoProfile -File wsm/scripts/build-vgpu.ps1` succeeded with `--locked` (0.21 s), and `iNT/tests/gpu.py` passed **6/6 OK** (6.242 s).

## 2026-12-25 22:53:58 UTC+08:00 · WSApple · 缩短 iOS System Mode 启动等待

- 根据 D27AP 24C69 的既有诊断日志 `phase5a-pkd2-12-20261225-2008`，开启跟踪、离线且时钟除数为 12 时，从首条计时陷入至首次 `system-scanout` 约 796 秒。backboardd 在此期间为 IOAcceleratorES 重试 300 次，单次等待 100 毫秒客体时间，合计约 363 秒宿主时间。这个样本不是默认配置的交互耗时。
- 静态核对 QuartzCore 查询分支：成功但为空的迭代器会引发重试。只对可送显且面板就绪的进程、仅按 IOProviderClass 批量枚举 IOAcceleratorES 时报告不支持。保留单项查找、通知、其他匹配及原版软件送显路径；不改客体时钟、超时或固件。
- 在 WSM 私有桥增加可选 `phase3_boot_poll`，合并队列深度和死名监视，只有真正检查 NO_SENDERS 时才请求发送权状态。旧 DLL 回退到既有查询。指定端口收件直接查表，不再遍历所有端口。launchd 的子进程退出探测遵守已有 4 毫秒间隔。
- 减少已驻留页的重复查表。Unicorn 用页号索引共享缓存物理槽，非共享取指继续由物理映射检查执行权限。未修改调度量子或 Windows 全局定时器。
- 离线验证：4 项 Rust 定向测试、配套 Release DLL 的 `trust_ports.exe` 与 `--boot-statuses` 均通过。按要求未启动 iOS，未验证 180 秒目标；复测需记录真实窗口绘制及可交互时间，不能从旧样本直接扣减等待推算达标。

## 2026-12-25 23:50:50 UTC+08:00 · WSApple · 诊断通知与连续共享映射

- 24C69 的 MobileGestalt 在只读诊断设备缺失时会注册匹配通知，再等待 5 秒客体时间。仅 D27AP 对单一 IOProviderClass 的 AppleDiagnosticDataAccessReadOnly、IOServiceMatched 64 位通知返回不支持。保持消息和接收权校验，不持有唤醒权，不影响其他通知或设备。
- 共享内存提升和接收时，按相同所有权、宿主地址连续的区间向 Unicorn 注册，源端按权限切分，减少大块图层每 16 KiB 重复刷新 TLB。保留逐页文件来源、别名、区域和清除状态。跨进程挂起计数改用无锁 atomic_ref，轮询只读，不更改检查频率。
- x64 构建、trust_ports（含两种设备配置、错误端口、近似名称、其他事件和 NO_SENDERS 计数）、--boot-statuses、ARM64 mementry 和 remap 均通过。
- 一次 180 秒离线启动（build/phase5a-perf-20261225-2346，D27AP 24C69，新数据卷，时钟除数 4，禁用缺失作业，带跟踪和窗口）已验证目标系统镜像。workers/17.stderr.log:7589 和 33.stderr.log:4360 确认两处查询返回不支持。宿主约 180 秒后以 125 退出，日志标记 instruction-budget，没有有效绘制或交互证据，未达到三分钟目标。

## 2026-12-26 02:25:48 UTC+08:00 · WSApple · 减少偏好访问和时钟陷入开销

- 上一轮 workers/29.stderr.log 中，SpringBoard 与 backboardd 的偏好读取检查共 959 次返回 ENOSYS。复用项目提交 a7c6a7d 的 cfprefsd 读取检查及 codesign 断言，保留调用方身份、在线客户端、文件类型及权限位验证。没有预填激活或迁移状态。
- 使用已校验的固定挂载根句柄复用系统数据卷宿主前缀，以及固件的 System/Library/FeatureFlags 目录。重新挂载即释放；不缓存可变目录、最终文件或负结果。扩展 inbox 测试覆盖目录替换、缺失文件创建及根句柄释放。
- 旧日志中约四成调用为无参数时钟陷入，先读取 X16，-3/-4 不读取 X0 至 X7；保留定时器、预算、调度和诊断路径。
- x64 宿主编译成功，inbox.exe 与 codesign.exe（signed-probe）通过。未重复启动整机，本批耗时收益待实测。

## 2026-12-26 02:43:13 UTC+08:00 · WSApple · 按消息暂存 Mach 权利

- WSM 发送路径原本持全局锁复制发送者整张端口表。现在仅复制目的、回复和端口描述符使用的名字；先全部取样再依次校验，避免同一名字重复移动时重用已消费的权利。队列等待后重新取样，验证及环路检查成功后只提交实际移动过的名字，保留其他通知和预留名。
- 构建脚本从固定版本重新应用补丁。离线 Release 构建和 39 项 Rust 测试通过，新增用例覆盖重复移动、失败及队列满不扣权、成功消费与无关名字保留。新版 DLL 的 trust_ports --boot-statuses 通过。未重启 iOS，未测整机收益。

## 2026-12-26 02:50:18 UTC+08:00 · WSApple · 减少同线程轮转和关键子进程重复扫描

- 就绪队列为空时，轮转先保留当前 CPU，照常收集等待结果和工作队列；如需启动新线程再保存上下文。再次选中当前线程时不做保存、恢复往返，仍更新线程端口、同步代次、返回值和调度量子。
- 连续执行客体代码时，关键子进程的退出扫描每毫秒至多一次，预算、暂停、取消检查保持原频率。系统调用、等待和返回调度器时仍立即检查退出。
- x64 构建成功。ulock 和 workqueue 通过；exclusive 初次漏传系统根，按 firmware.py 指定 --sysroot 24C69 后退出码为 0，标准输出与错误为空。未做额外整机启动。

## 2026-12-26 02:56:44 UTC+08:00 · WSApple · 批量读取 dyld 镜像索引与 slide 起点

- 24C69 共享缓存有 4822 个镜像项。一次读取已限长的记录数组，64 KiB 窗口复用邻近安装路径，保留 1024 字节名称限制、终止符、地址与别名校验。按本机固件实际偏移模拟，记录及路径从 9644 次读取降为 1 + 6 次，不含头部和 trie，不代表整机耗时。
- 每个映射按需缓存最多 4 KiB 的 slide 起点，文件范围仍受已校验的表长限制，实际页读取、重定位链校验和指针认证仍在缺页时进行。
- x64 构建成功。初次复用现成 cache、cacheprotect 夹具因额外依赖 libSystem 导致 5 项加载失败；按 ld64.py 重新链接独立夹具后 8 项定向测试通过，含新增跨窗口、乱序及文件末尾无终止符用例。未重复启动 iOS。

## 2026-12-26 03:20:38 UTC+08:00 · WSApple · 空闲系统任务按 Mach 消息入队唤醒

- 上一版 0bbd224 的 180 秒实机验收（build/phase5a-perf-20261226-0259，24C69，禁网，时钟除数 4，新数据卷）镜像验证通过，budget-timeout 退出 125，未获有效首帧或响应。与 20261225-2346 同阶段对齐，SpringBoard 的 cache_pages=13312 从约 175 秒提前到 116 秒；只是中间进度，不能推算总耗时。
- 为缩短多轮跨进程请求等待，WSM 让队列从空到非空时通知接收者，接收权转移时解绑并随交付重新绑定。仅本地 supervisor 可为对应 PID 和审计版本注册，子进程仅继承 SYNCHRONIZE，exec 复用。空闲时与子进程退出一起等待，信号只提前已有检查，保留 3 ms 轮询、旧 DLL 回退和原有预算。
- 初次构建发现补丁上下文重叠，合并后从固定源码包离线重建通过。40 项 Rust 测试、x64 宿主编译和 trust_ports --boot-statuses 通过，含事件复位和接收权转移。未重复整机启动，本次改动的端到端收益待测。

## 2026-12-26 11:29:00 UTC+08:00 · WSApple · 让选中的不公平锁等待者先运行

- 旧 SpringBoard 日志短时间内密集出现 ulock_wait2。单 CPU 调度器会先把解锁者排回队首，再收集已唤醒的等待者，解锁者可能立即重新抢锁。仅在无其他就绪线程、只有一条单唤醒不公平锁交接记录时，先收集再排入解锁者；保留原有 QoS 选择、广播、超时及已就绪线程顺序。Unicorn 与 WSM 探针采用相同顺序。
- 在 ARM64 ulock 用例里检查解锁调用返回时等待者已运行。上轮旧宿主复现，新 x64 宿主执行 ulock（含两名等待者、超时及普通比较）和 workqueue 均退出 0。修正 WSM 探针 pauth.hpp 的头文件相对路径，使用构建脚本现有的 src 搜索路径编译对象通过。未运行完整 WSM 或再次启动 iOS，整机耗时未验证。

## 2026-12-26 11:43:16 UTC+08:00 · WSApple · 保留 Mach 突发消息的就绪状态

- WSM 只在队列从空变成非空时发信号。旧宿主取一条便清除整个深度快照，已排队的后续消息或转交前的积压消息可能多等一轮 3 ms 轮询。现在每次成功取出只扣一条，失败清掉旧提示，接收权交付后立即安排复查。仍由真实接收操作取出队首，保留小缓冲区重试、队列容量和断开处理。
- 合并工作队列与阻塞接收对同一 Mach 名字的权限、端口存在性及消息检查，区分已失效、空和就绪。普通端口一次查表；端口集合仍按原次序选择，实际接收后才轮转。
- x64 宿主与 trust_ports 编译通过。trust_ports 默认、--boot-statuses、--service-bootstrap 均退出 0，含接收权转交前排入两条消息、短缓冲区保留、无额外轮询按序收取、审计身份和端口集合失效检查。ARM64 machwait、portset、machevent、workqueue、ulock 均退出 0。检测到其他整机实验并行运行，本批未启动 iOS，未宣称三分钟达标。

## 2026-12-26 14:03:42 UTC+08:00 · WSApple · 缩短 Unicorn 地址转换的页表查询路径

- TLB 回填时，pageProtection 原先每次都从有序映射查找客体页。增加 4096 个按页号索引的节点指针槽（x64 每个进程 32 KiB），命中时直接读取节点，碰撞时回退原查找。只保存有效节点，页表插入不移动节点，删除前逐页清掉匹配指针。权限、延迟加载和私有内存计费仍按当前状态执行。
- x64 宿主使用现有 Unicorn 静态库编译成功，mig.hpp 的 imeCaret 聚合初始化仍有警告。合成共享缓存的执行重映射、分支目标撤权、读取与 slide、权限、动态区复制、延迟保护和永久页覆盖共 7 项通过。重映射夹具复用主工作树的 cache-remap。整机收益另行验证。

## 2026-12-26 14:08:24 UTC+08:00 · WSApple · eae9b72 限时启动结果

- build/phase5a-perf-20261226-1405 在 24C69 上沿用新数据卷、禁网、禁用缺失作业、时钟除数 4、窗口和跟踪。镜像验证通过，180 秒 budget-timeout 退出 125，未捕获首帧，未验证主屏或交互。
- 按启动日志首个时钟与 SpringBoard 各节点前最近的时钟差折算，13312 页从约 116.4 秒提前到 98.0 秒，17408 页从 159.9 秒提前到 129.0 秒，结束前已达 18432 页。期间主工作树另启 gpu-next，且两轮之间有多项提交，不能单独归因。
- backboardd 的 workers/17.stderr.log 有 4130 次 MIG 2881 返回 0xe00002c7，末段反复伴随定时器和日志写入。尚无证据表明该调用阻塞首帧。按少测要求未追加第二轮整机测试。

## 2026-12-26 14:54:01 UTC+08:00 · WSApple · 软件合成、命名信号量和系统调用跟踪

- 旧 1405 日志显示 backboardd 从约第 39 秒开始，4130 次枚举 IOAcceleratorES 得到不支持。此分支只提供软件送显，给实际获得 scanout 的已验证合成进程默认传入 RB_DISABLE_GPU=1，已有同名设置优先。未修改主工作树的 GPU 路径，也未预填用户激活或迁移状态。
- SpringBoard 的 sem_open 返回 ENOSYS。移植 a2bd388 的启动会话内命名信号量及定向用例，增加跨进程引用计数，避免 unlink 后仍持有的句柄误用新对象。关闭或正常销毁进程对象时归还引用。强制终止宿主可能让槽位留到本次会话结束。只覆盖 open、close、unlink、trywait 和 post。
- 将调用头与至多 8 个十六进制参数合并为一次 stderr 输出，保留阻塞前可见性。x64 构建成功，既有 imeCaret 初始化警告仍在。GPT-6 Luna 子代理重新编译并执行 codesign 测试通过，包含未关闭句柄隔离和最后关闭后复用。整机跟踪另记。

## 2026-12-26 15:01:05 UTC+08:00 · WSApple · dyld 地址转换采用分块索引

- GPT-6 Luna 跟踪 c77a71d，证据 build/phase5a-perf-20261226-0654Z。与 gpu-live 并行，24C69 新数据卷，时钟除数 4。backboardd.firstboot_check 和 keyboard-flush.boot 已创建成功。SpringBoard 在约 129.7 秒到达 17408 页，Setup 首条时钟约 167.4 秒，最终 180 秒预算超时退出 125，首帧与主屏均未验证。
- MIG 2881 的不支持回复仍为 4086 次，旧样本 4130 次。撤掉自动添加的 RB_DISABLE_GPU 设置，保留原来的客体环境和软件送显路径。
- 将 Unicorn 共享缓存页号到物理槽位的哈希表换成两级索引。顶层按已验证的地址范围分配，每个有驻留页的 16 MiB 区间按需分配 4 KiB 槽位表。零值表示缺页。客体权限、物理页顺序、驻留计费和缺页加载逻辑保持不变。
- x64 宿主编译成功，既有 imeCaret 初始化警告仍在。Luna 执行 cache.py 的重映射、分支目标撤权、读取与 slide、权限、动态区复制、跨 256 MiB 稀疏映射延迟保护和永久覆盖共 7 项通过。

## 2026-12-26 15:04:34 UTC+08:00 · WSApple · 74776a2 的 180 秒验收

- GPT-6 Luna 在 build/phase5a-perf-20261226-0700Z 运行相同的 24C69 新数据卷、禁网、时钟除数 4、窗口跟踪和缺失作业禁用配置。镜像验证成功，180 秒预算到期退出 125。panelPower=true，DesiredIconState 已写入 2959 字节，未进入 Setup，未见 system-paint 或 panel.bmp，三分钟首帧、主屏及交互均未通过。
- 以启动日志首个 trap[-3] 对齐，按 24 MHz 和时钟除数 4 换算。SpringBoard 到 4096、13312、17408、18432 页分别约 36.1、113.5、152.7、179.9 秒，上一轮为 46.2、98.6、129.7、161.2 秒。早段提前，后段落后。backboardd 仍有 4390 次 MIG 2881 不支持。命名信号量 firstboot_check 和 keyboard-flush.boot 成功创建。
- 测试开始约 15 秒后主工作树的 gpu-n 启动，收尾时另有 36 个 iuwp 进程。两轮都存在并发，不能据此判断独占机器时的速度或分块索引的净收益。保留原始证据，未改动并行实验。

## 2026-12-26 16:49:26 UTC+08:00 · WSApple · 复用 Mach 接收端口表节点

- 工作队列和阻塞接收在系统调用后反复查询一批固定 Mach 名字。按名字去掉低 8 位后的索引保留 512 个节点指针，每个 x64 任务增加 4 KiB。槽位冲突回退有序表查找，不缓存缺失名字、消息深度、集合顺序或接收权。端口集合仍按当前成员次序扫描，端口销毁在 extract 前失效对应节点，接收权转交时仍检查实时 transit。
- x64 宿主编译通过，已有 imeCaret 警告仍在。确认 GPU 宿主与实验脚本退出后，GPT-6 Luna 重建 trust_ports，默认、--boot-statuses、--service-bootstrap 均退出 0，覆盖接收权转交、端口销毁后就绪检查、消息顺序与回压。测试构建另有 winsock2.h 包含顺序警告。

## 2026-12-26 16:58:31 UTC+08:00 · WSApple · 独占验收与虚拟内存首次适配

- 30f3e11 的独占测试 build/phase5a-perf-20261226-0849Z 由 GPT-6 Luna 运行，未发现并行 GPU 实验或其他 iuwp。开跑前 CPU 占用 75%、可用内存 6349 MB，约 82 秒时为 100% 和 2157 MB。SpringBoard 约 49.9 秒至 4096 页，101.6 秒至 8192 页，155.8 秒至 17408 页。180 秒时宿主返回 125，未拉起 Setup 或绘制有效帧。backboardd 收到 4006 条 MIG 2881 不支持，尚不能据此确认是关键路径。
- 原 freeRange 对每个已占用页重复执行 lower_bound。维护连续占用区间，首次适配按对齐要求跳过整段地址，保留提示地址回绕、空洞复用、冷文件页和 PROT_NONE。dyld 整段按原方式排除。连续插入页表时复用插入位置。
- 新夹具首次将跨空洞释放交给 BSD munmap，返回 19。查明其要求范围全覆盖后改为同时断言 BSD 返回 ENOMEM 及 Mach 可以跨空洞释放。x64 编译成功，Luna 在独立工作树验证 memory 正常、写保护和解除映射三条路径全部通过。

## 2026-12-26 17:02:11 UTC+08:00 · WSApple · 为独占启动增加分进程耗时采样

- 将既有 IUWP_PROFILE_TRANSLATION=1 诊断开关传给开启跟踪的系统宿主子进程，仅在 Windows helper 环境中传入这一固定值。客体 envp、非跟踪启动和普通应用不变。复用已有的关键子进程检查，在客体执行期间每约 5 秒输出 iUWPBootCpu，不引入定时线程。
- process_cpu_ms 是 Windows 进程自创建以来的内核及用户 CPU 时间。其他累计时间从本次映像执行起算，emu_ms 含 translation_ms 与 interrupt_ms，scheduler_ms 含 wait_ms，不能直接相加。墙钟可能包含抢占，空闲期没有新块时不会强行唤醒采样。
- x64 构建成功。Luna 已补验 395bfae 的 mementry、remap 和 7 个 cache 用例，连同 3 条 memory 路径共 12 项通过。新计时开关由 Luna 在独占启动 build/phase5a-perf-20261226-0900Z 中启用，确认 launchd、SpringBoard、backboardd、lsd 均有计时记录。

## 2026-12-26 17:10:05 UTC+08:00 · WSApple · 降低具备入队唤醒事件时的空队列轮询负担

- 3261b08 的独占计时测试 build/phase5a-perf-20261226-0900Z 由 GPT-6 Luna 执行。SpringBoard 本轮为 PID 17，约 123.5 秒到达 17408 页，Setup 约 165.5 秒开始执行，最终 180 秒 budget-timeout，退出 125，无有效首帧。最后一个 SpringBoard 样本为映像执行 160.0 秒、进程 CPU 101.0 秒、模拟执行 103.8 秒（含翻译 14.3 秒及中断 12.4 秒）、调度 56.2 秒（含空闲等待 41.5 秒）。部分长时间空闲的后台服务在等待以外也累计了约 10 秒调度墙钟，不能将这部分全算作 CPU。
- 对有 WSM 唤醒事件和队列深度接口的安静接收端，将保底轮询间隔从 3 ms 调整为 12 ms。空闲时仍由事件即时唤醒，忙时每 3 ms 检查一次事件，唤醒后重新查询真实队列。对死亡通知、NO_SENDERS、积压或暂时无法接收、同步服务等待及旧接口保留快速轮询。未修改客体时钟或计时器期限。
- x64 编译通过，Luna 重编 trust_ports，默认、--boot-statuses、--service-bootstrap 均退出 0。已有 imeCaret 与 winsock2.h 警告仍在。整机净收益尚未验证。

## 2026-12-26 17:17:32 UTC+08:00 · WSApple · 撤回延长空队列保底轮询间隔的实验

- Luna 对 5951e96 做独占验收，build/phase5a-perf-20261226-0911Z。启动前 CPU 约 29%–34%、可用内存约 9 GiB，未发现并行 GPU 实验。第 180 秒仍未见首帧。SpringBoard 到 13312 页约 172.1 秒，上一轮 89.6 秒。最后样本中调度减去等待约 19.6 秒，累计等待约 86.2 秒。启动全程负载不恒定，这个差异不能单独归因于轮询间隔。
- workers/18.stderr.log 第 15763 行附近，约第 103.3 至 122.2 秒之间没有新的时钟陷入，下一笔接收来自 followupd（PID 43）。还没有证据证明整个间隔都由该服务导致。鉴于未见净收益且延长保底间隔有额外延迟风险，恢复 3261b08 的事件唤醒和 3 ms 轮询。保留独立验证的端口节点、虚拟地址首次适配和诊断采样改动。

## 2026-12-26 17:31:39 UTC+08:00 · WSApple · 批量读取系统调用参数并定位客体热点

- Unicorn 非时钟陷入将 X0 至 X7 合并为一次 uc_reg_read_batch，保留 X16 分派、SVC 指令校验和时钟陷入不读参数的路径。仍读取完整八个寄存器，避免复用跟踪表的参数个数而漏掉多路复用调用的参数。
- 将现有 IUWP_PROFILE_GUEST=1 作为可选宿主开关传到开启跟踪的系统子进程，用于按共享缓存镜像和客体地址定位块入口热点。仅转发值为 1 的两个固定诊断开关，不修改客体环境和未启用采样时的预算检查。
- x64 宿主构建成功，既有 imeCaret 初始化警告仍在。GPT-6 Luna 独立验证 memory、mementry、remap、workqueue、machwait、portset、machevent 和 ulock 共 8 项通过。下一次带客体采样的启动用于诊断，采样本身增加跟踪开销。

## 2026-12-26 17:52:14 UTC+08:00 · WSApple · x64 本地停止模式下精简客体读取路径

- Luna 的 0931Z 客体采样启动耗时 180.67 秒，预算退出 125，未进入 Setup、未见首帧。SpringBoard 到 17408 页约 170.07 秒。13312 至 17408 页间主要是 libobjc、CoreFoundation 和分配器，末段 4469 个样本中 1608 个位于 vImage。客体采样有开销，不能直接与无采样运行比速度。
- 为这些共享的访存路径增加 x64 专用补丁，纳入构建指纹。仅在停止请求限于执行线程、前一条 IR 是读取且同步全局寄存器后机器码位置仍等于读取返回地址时，将停止判断移至慢路径。直接命中无需回调；慢路径按原读取地址恢复 PC。其他情况保留原检查，未改时钟、预算和固件。
- 独立 x64 库与宿主构建成功，既有初始化警告仍在。Luna 用新旧两库验证同步读写停止、正常跨页读取、独立单页读取权限故障和公共引擎异步超时，均通过。新宿主 memory、remap、ulock、mementry 通过。
- 已知限制：最初组合测试先跨页读，再撤销第二页读权限并重读，新旧库均返回 UC_ERR_OK，未得到预期的 UC_ERR_READ_PROT。现有独立用例不覆盖这个组合，本次未修复或宣称组合通过。

## 2026-12-26 17:58:12 UTC+08:00 · WSApple · 6f6b6bc 独占启动与主线程等待归因

- Luna 使用独立 x64 宿主，确认 GPU、其他 iuwp 和构建空闲，可用内存约 8.55 GB，CPU 12%。沿用 0900Z 配置，开启 IUWP_PROFILE_TRANSLATION，关闭客体采样，仅跑一次。build/phase5a-perf-20261226-0952Z 在 180 秒预算退出 125，未启动 Setup、没有 system-paint 或面板截图。不能据此确认新补丁提速。
- SpringBoard 约第 164 秒达到 8192 页，末个进程样本 elapsed 147.436 秒，CPU 26.984 秒，模拟 45.065 秒，调度 102.339 秒（含等待 87.900 秒）。较快的 0900Z 末样本等待 41.493 秒。墙钟跨度和进度都不同，不能做单变量比较。
- 配对 workers/18.stderr.log 的 waiting thread=1 与 resumed thread=1，按回复的 audit-pid、audit-version 对照 system-image；以两端之前最近一次 trap[-3] 时钟差除以 6000000 估算。16173–16452 行等 profiled（41）约 30.5 秒，13427–14397 行等 mobileactivationd（38）约 25.1 秒，3055–3106 行等 backboardd（17）约 10.3 秒。0900Z 的 workers/17.stderr.log 同样三段约 12.1、8.8、3.9 秒。合计差约 41 秒，含其他线程、调度和时钟取样误差。下一步优先检查多个服务共用的冷启动成本，保持真实服务应答。

## 2026-12-26 18:06:18 UTC+08:00 · WSApple · 提前扩容活跃的 16 KiB 软件 TLB

- 对照 0900Z 与 0952Z，profiled 的 open 为 701/695 次、openat 均 379 次，mobileactivationd 的 open 均 358 次，但 CPU 和墙钟时间不同。0931Z 的 profiled、lsd 样本密集在多镜像客体访问。Unicorn 初始 TLB 为 256 槽，仅刷新时调整容量，即使随后有长时间遍历也可能维持小表。
- x64 仅对本地停止、存在共享缓存且页大小 16 KiB 的引擎，在已有刷新点将达到过 128 个活跃条目的 MMU 表扩至至少 4096 槽，保留后续增长、分配失败回退、失效和权限语义。代价是活跃表占用和整表刷新工作量增加。启动采样增加累计 tlb_fills，统计虚拟地址回填回调次数。
- Luna 用同一指针遍历程序验证 1024 页、128 轮，6f6b6bc 库回填 131072 次，新库 1024 次，两者都正确完成链式读取并在解除映射后报告读故障。随后把预期回填量写成断言。新库 unicorn_store_exit 通过，x64 宿主构建成功，已有初始化警告仍在。这是特定访存模式的回填对照，不能换算为整机加速比。

## 2026-12-26 18:14:03 UTC+08:00 · WSApple · 28d3255 整机启动到 Setup 的时间线

- Luna 对最终指针链回填断言和 7 项缓存回归验证通过。build/phase5a-perf-20261226-1007Z 使用相同 24C69 系统根、时钟除数 4 和全新数据，保留 CPU 统计、未开客体 PC 采样。预检及运行采样未见外部 GPU、其他 iuwp 或构建竞争。
- 相对启动初始时钟，SpringBoard 约 22.8 秒开始，125.7 秒到 17408 页，154.4 秒到 18432 页。Setup（PID 48）约 159.5 秒开始，166.9 秒到 8192 页。较 0900Z 的 Setup 提前约 6 秒，单次不能确认因果。末次 SpringBoard 样本 CPU 94.093 秒，模拟 100.927 秒，等待 42.676 秒，回填 1783530 次。Setup 末次样本运行 20.144 秒，CPU 15.015 秒，翻译 4.087 秒，等待 2.994 秒，11680 页、301283 次回填。
- phase5a.json 证实 Setup 已启动并恢复，与 backboardd 有 QuartzCore 消息交换，但 warmupReady=false、screenState=no-frame，既没有 system-paint 也没有 panel.bmp。180 秒预算退出 125，仍未达到三分钟目标。

## 2026-12-26 18:19:00 UTC+08:00 · WSApple · 减少 WSM 私有管道轮询读写开销

- 私有管道两端各保留 4 KiB 输入缓冲。长度仍由同一个 8 MiB 上限检查，完整短消息直接从缓冲解析，分段或大型消息仍按声明长度读完。复用序列化缓冲，超过 64 KiB 的容量用后释放。沿用原 JSON、长度前缀、同步应答、撤销检查和 3 ms 保底轮询；普通 TCP 连接不启用预读。
- Luna 在独立树构建 release，Rust 42 项通过，0 失败，3 项未选。包含新增的分段、连续帧、截断、非法长度和损坏正文，以及两种传输上的混合轮询。
- 旧新新旧对照，每次对一条本地私有管道发送 10000 次空队列轮询。4 个接收端耗时 0.5476/0.4810/0.4620/0.4823 秒，64 个接收端 0.7556/0.6200/0.5814/0.6316 秒。样本较小，仅说明此路径开销有下降迹象，不推算整机收益。

## 2026-12-26 18:23:28 UTC+08:00 · WSApple · A64 寄存器比较紧接条件跳转

- 对 0931Z 的 SpringBoard 40797 个客体 PC 样本，沿每个入口最多读取 32 条指令到首个分支。紧接寄存器比较的 b.eq 和 b.ne 分别有 2489、1735 个样本，lsd 与 profiled 也常见。这是样本所处代码形态，不能等同于执行时间占比。
- x64 的 iUWP 翻译器把已有的 CMP 立即数分支处理扩展到无移位的寄存器 CMP。仅同一个翻译块内紧邻的受支持条件、分支指令没有代码钩子且两个操作数都不是零寄存器时，按原宽度直接比较，完整生成 NZCV。保留零寄存器、移位、其他标志条件和不相邻指令的原路径。
- Luna 将 unicorn_compare.c 分别链接 28d3255 和新库，32/64 位 × 5 种形式 × 14 种条件 × 100 对输入，每库 14000 例，跳转结果与 NZCV 均符合独立计算。宿主已重新链接，SHA-256 前缀 C809BCBE。

## 2026-12-26 18:31:08 UTC+08:00 · WSApple · 首帧淡入核验与补充截图

- Luna 1023Z 独占整机记录中，运行前可用内存约 9.9 GB、CPU 10%，未观察到 GPU 或其他宿主并发。Setup 约 141 秒启动，163.2 秒到 12288 页，完成预热。启动日志第 59278 行 system-panel 首次取得图像，第 59318 行 system-paint 夹在约 165.98 和 167.21 秒之间。phase5a.json 首帧、面板与窗口均 verified，screenState 为 welcome-coversheet，背板与窗口后续序列到 71，最终 180 秒预算退出 125。
- 原始 panel.bmp 虽为非均匀的 1170×2532 图像，RGB 仅 0–1，肉眼几乎全黑。为避免只凭淡入第一帧宣称欢迎页已清晰可见，在 --window、--trace 和已有截图参数下增加宿主选项 IUWP_BOOT_CAPTURE_CONTRAST=1。原始首帧记录不变，同时用新文件另存至少 512 个暗像素和 512 个亮像素的首张候选图，记录帧身份和窗口启动计时基准，便于与 window-scanout 的 tick 核对。阈值仅用于选择补充截图，仍需目视检查。未启用时不扫描其他帧。宿主已重新编译。

## 2026-12-26 18:37:15 UTC+08:00 · WSApple · 三分钟内可见首次启动欢迎界面

- f205161，Luna 独占验证目录 build/phase5a-perf-20261226-1031Z-contrast。启动前 CPU 4%、可用内存约 9.4 GB，未观察到其他 GPU 实验、iuwp 或编译。独立 24C69 数据卷，系统根 phase5a-pkd2-root-24C69-2007，关闭网络，390×844@3，时钟除数 4，进程上限 64，指令限额 600000000000，180000 ms 墙钟预算。启用 CPU 统计及补充截图，不预写主屏偏好。宿主和 WSM 哈希分别与 phase5a.json 的 0e563a7e…、791415be… 一致。
- startup.stderr.log 第 2 行窗口计时基准 950744718 ms。序列 1 在 950913890 ms 绘制，耗时 169.172 秒。第 61877 行补充截图与第 61880 行窗口实际绘制对应到 workers/17.stderr.log 第 165730 行同一 backboardd 提交，PID 17、version 31、token 2、surface 5、sequence 2。窗口 tick 950916359，差值 171641 ms。独立核对宿主日志文件创建到补充 BMP 写完为 172.676 秒。
- 目视核验 panel.bmp.contrast.bmp（1170×2532，SHA-256 769bc79c2a128dd0dff3564331b369a79fc56026a891e01f892740392aea638f），状态栏、Swipe up to open、信息图标和手势条清晰可见。原始 panel.bmp 单独保留。phase5a.json 的 firstFrame、windowPaint、panelOutput 通过，screenState=welcome-coversheet，Setup PID 48 的 warmupReady=true。到 180 秒测试预算结束，退出 125。该次到达欢迎界面在三分钟内，未验证上滑交互、主屏或完整 Phase 5A，不代表所有负载下稳定达标。

## 2026-12-26 18:50:52 UTC+08:00 · Integrate the system boot branch

Merged origin/perf/wsapple-ios-system-boot at 84f97ff into the runtime tree at b61ca80. Moved the former WSM patches into core/ipc, including buffered pipes, batched port queries, wake events and transactional send staging. Included vouchers and port arrays in the snapshot and preserved HID and stashed rights. The Unicorn scheduler keeps awakened threads ahead of their signaller and skips a context round trip only when the same thread continues.

Passed the x64 host test build (including 67 cache and system-root tests), 36 IPC and 35 bridge tests in debug and release, the boot-status and service-bootstrap probes, and the staged whitespace check. Full firmware boot timing was not remeasured.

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

## 2026-12-26 18:59:35 UTC+08:00 · Integrate system GPU work and consolidate remote branches

Merged perf/wsapple-ios-system-gpu at 51dcc47 on top of the boot merge 1fc4c59. Kept the refactored graphics and IPC modules, application audio and presentation, shared semaphore lifetimes and both GPU paths. System Metal uses Runtime/System/iUWPGPU.bundle so it can coexist with the application bundle. The compositor now advertises its registered accelerator even with scanout enabled. Standalone applications can still clear a frame through the display endpoint before creating a Metal device. Added a regression for accelerator discovery with scanout.

Built the vGPU DLL and adapted the Windows ARM64 boot bridge and component kit to use the workspace sources. The ARM64 workflow now follows main and checks the two shared-texture exports. The x64 test build, Quick suite, 67 cache/system-root tests, 59 Phase 5A tests, 36 IPC and 35 bridge tests, three Unicorn probes, six application GPU tests, arm64e plug-in load, system GPU process and DirectComposition tests passed. Rechecked the boot-status and service-bootstrap probes. The ARM64 kit cross-build, PE checks and exported locked Cargo metadata passed. Native ARM64 execution and full firmware boot were not repeated.

The default branch main at f353b5e is an ancestor of the integration tree. There were no open pull requests. Verified the following annotated tags on origin before retiring the corresponding merged branches. The intended update fast-forwards main and removes only these exact tips in one atomic push.

- codex/ios-runtime-infra at b61ca80 via archive/codex-ios-runtime-infra-20261226
- perf/wsapple-ios-system-boot at 84f97ff via archive/perf-wsapple-ios-system-boot-20261226
- perf/wsapple-ios-system-gpu at 51dcc47 via archive/perf-wsapple-ios-system-gpu-20261226

## 2026-12-26 19:51:26 UTC+08:00 · Consolidate iOS Phase 5A and 5B infrastructure

Shared Windows vGPU path resolution, DLL bindings and Metal bundle metadata between the system and independent application paths. Kept the system broker and worker responsible for adapter matching and shared textures. Application callbacks retain clear-only support and bounded client commands. The arm64e system and arm64 application bundles remain separate so either can be rebuilt without replacing the other.

Exposed SystemGpu through the root build. Added Phase5Infra for offline checks and Phase5A / Phase5A-iOS for SystemBoot or explicit firmware collection. Forwarded display and execution limits, preserved failed reports and exit status, and aligned the Phase5B aliases. Shared host metadata between the window and Metal/audio collectors and covered both presentation trace formats. Documented the commands and evidence boundaries in docs/phase5-ios.md.

On Windows x64, the test build with Bridge and SystemGpu, the GPU worker and DirectComposition checks, the arm64e plug-in load, six application GPU cases, Quick, all six SystemBoot groups and 102 Phase5Infra tests passed. Calculator and FileManager on 24C69 passed window restoration, isolation and editing checks. Metal/audio trace tests used fixtures. Native Windows ARM64 and end-to-end audio playback were not tested.

A 24C69 system run verified launchd and the target images, including SpringBoard and backboardd. The runtime exited with code 125 after the 120-second budget and produced no panel record. The collector returned failure and retained phase5a.json under .local/phase5a/infra-20261226-194636. First frame, home screen and interaction remain unverified. A separate bounded run confirmed that 2000 ms and 3,000,000,000 instructions reach the collector.

## 2026-12-26 20:01:43 UTC+08:00 · Review duplicate implementations across WSApple

Reviewed origin/main at 9a7d022. Compared all 830 tracked blobs and scanned 622 source files for matching blocks and similar function bodies. Followed callers across the two runtimes, tools and tests. Recorded evidence, ownership boundaries and regression suggestions in [the duplicate implementation review](docs/duplicate-implementations.md). Kept the review separate from changes to runtime behavior.

The independent iOS launcher retained IUWP_SUPERVISED and changed the firmware-free sample's exit from 37 to 125. WSM writev skipped the last byte of a first vector larger than 16 MiB and wrote the next vector. Both observations were repeated locally on Windows x64. The existing Darwin matrix passed. APFS root selection differs in source and still needs a volume fixture to check its effect. The WSM release build passed after restoring the local CMake install prefix to the Cargo output directory. Verified all 65 links in the review. Local scan tables and probes remain under .local/audit-9a7d022.

## 2026-12-26 20:14:55 UTC+08:00 · Clear inherited supervision on independent launches

Shared the independent session variable list between the root, workspace and IPA launchers and included it in both iNT kits. Kept workspace-only data and launch options separate. The firmware-free launcher probe failed with exit 125 before the fix and returned 37 afterward. The Darwin matrix, Quick and both Phase 1 workspace probes passed.

## 2026-12-26 20:15:26 UTC+08:00 · Stop vector I/O at the first short transfer in WSM

Unified vector traversal for reads and writes while retaining the per-operation error handling and guarded dispatch. The new first-vector regression failed on the old loop. All ten phase4_files cases now pass, including an ordered retry of the two remaining bytes. The standalone ARM64 probe also confirmed both the small control and the short 16 MiB prefix.

## 2026-12-26 20:21:23 UTC+08:00 · Share iOS worker checks, DNS answers, boot rows and Metal batch encoding

Kept the Windows handle and slot together through worker operations, shared plist leaf checks and DNS answer selection, and unified the two boot result writers. Metal now packs item headers in one function while retaining the separate resident prefix and lock order. Shared GPU test color helpers and removed four byte-identical stubs after redirecting both Metal builds to the system copies. The x64 test build with SystemGpu and Bridge passed, including worker, preference, IPC, GPU process and DirectComposition checks. The arm64e bundle load, six GPU cases on 24C69 and three local DNS cases passed. The build retained existing conditional skips.

## 2026-12-26 20:22:31 UTC+08:00 · Unify APFS volume selection and firmware decoding paths

Both APFS consumers now resolve the same volume index and load attributes through one reader. They preserve separate subtree filtering, payload and resource fork policies. The new test first reproduced a failed in-memory read when the old root was superseded. It now matches streaming on regular and superseded volumes. Also shared the V3/V5 slide loop, literal and value FSE transitions and AEA root verification. Compared both AEA APIs on four formats before and after the change. All 20 runnable firmware tests passed, including last-word and empty-page slides. The external Cryptex inspection remained ignored.

## 2026-12-26 20:25:12 UTC+08:00 · Reuse Darwin suffix validation, app paths and VM execution helpers

Compared cache suffix boundary and alias fixtures in both implementations before switching the workspace to the existing ABI predicate. Activation and launch now share isolated roots and home paths without creating data during lookup. Internal and guest reads share one page fragment copier while protection checks remain at the caller. Dynarmic binds execution state once for both run and step. Workspace, ABI, IPC, Phase 1, execution, loader, Phase 3 IPC, Phase 4 files and VM suites passed, including partial file tails, zero filling, cross-page protection faults and internal reads.

## 2026-12-26 20:30:58 UTC+08:00 · Cover ambiguous and expired DNS-SD answers on loopback

The local fixture now emits duplicate TXT or SRV answers on the first query and can expire SRV immediately. Verified that ambiguous answers cause a retry and a zero TTL reports a missing target. All four local DNS tests passed.

## 2026-12-26 20:35:31 UTC+08:00 · Share x64 build setup and reconnect the iOS probe to the shared VM

Both builds now initialize MSVC, CMake and Ninja through the same PowerShell function and retain separate build trees. The probe was copying deleted WSM modules and calling a removed scheduler hook. It now imports wsapple-ipc directly. Only the x64 probe enables borrowed host views. Its scheduler respects suspension and handles completed waits before requeuing the caller.

The 24C69 pthread comparison first exited 251 because the probe did not expose suspended registers. The bridge now reports active and saved registers and applies pending wait results before inspection. Added a regression covering both contexts, uninitialized slots, the second result register and carry.

Verified tool discovery in plain and initialized x64 shells. All ten probe unit tests and the offline Unicorn comparisons passed. On 24C69 the system, Foundation, dispatch, pthread, mutex, condition and timer comparisons passed. TapLamp matched its button callback and every RGB pixel at 360 by 780. The Windows x64 workspace release suite also passed.

## 2026-12-26 20:41:42 UTC+08:00 · Preserve cached image identities for Darwin path lookups

The real 24C69 data-volume regression returned 12 after fstatat reported a cache address as the inode and fsgetpath could not find it. A synthetic cache indexing the on-disk loader reproduced the same failure, while the unindexed control passed. Record the first normalized path under the reported device and inode when stat returns cache metadata. This survives the temporary descriptor closing and leaves ordinary file lookup unchanged.

The focused pair, the full 68-case cache suite and the 24C69 data test passed. The full suite needs the freestanding fixtures linked by tests/ld64.py as in the test build. An intermediate plain build had overwritten those fixtures with libSystem imports. The 26C62 macOS data-volume and storage grant tests also passed. Both iOS engines passed the sysroot probe and again matched every TapLamp RGB pixel.

## 2026-12-26 20:42:19 UTC+08:00 · Record resolutions and regression evidence for all 17 audit items

Mapped each finding to its implementation commit and checks. Pinned the original review links to 9a7d022 and verified each referenced source path and line against that tree. Retained five intentional boundaries between layers and roles.

The release workspace passed 319 top-level Rust tests plus ten opt-in tests, with nine opt-in cases left unrun. Rechecked the shared Darwin launcher matrix, 102 Phase5Infra tests, all six SystemBoot groups and the 24C69 Calculator and FileManager scenarios after the VFS change. Full SpringBoard startup, macOS desktop login, audio playback and native Windows ARM64 remain outside the verified scope.

## 2026-12-26 21:06:27 UTC+08:00 · Benchmark verified iOS boot images and application first submissions

Added a repeatable startup runner for isolated firmware verification, the existing Phase 5A image checkpoint and the Phase 5B first UIKit submission. The application stage waits for a guest marker before testing visibility, so the Windows loading indicator cannot satisfy it. The boot observer follows exec transitions in worker logs, requires the collector's image checks and records budget exits separately from readiness. Incomplete or mismatched reports cannot serve as regression baselines.

The four new offline tests and all seven Phase5Infra groups passed. The initial short boot trial missed the targets. With the fixed 60 s budget and three billion instructions on 24C69 the baseline observed SpringBoard at 17.14 s and backboardd at 24.72 s before exit 125. This measures image loading only. The initial Calculator and FileManager first submissions were 14.03 and 24.94 s under variable background load. Three CLI verification runs had a 5.40 s median. Saved these runs under .local/startup-1f59abf for paired checks.

## 2026-12-26 21:10:38 UTC+08:00 · Reuse cache header bytes during full firmware verification

Inspect the common mapping table in a single 4 KiB prefix and extend to the previous 4 MiB bound only when needed. Feed the inspected prefix and remaining stream through the existing SHA-256 implementation on one handle. Use up to eight independent iOS member workers, retaining manifest order. New processes still verify every byte. Neither an unchanged timestamp nor a matching UUID proves unchanged contents.

All 18 workspace library and 20 runnable fwprep tests passed. Added a mapping that straddles the prefix and a same-size last-byte mutation. Three ABBA rounds on 24C69 verified all 87 members (6,423,150,592 bytes). The six-sample medians were 3096.5 ms for 1f59abf and 2121.2 ms for the new verifier, down 31.5 percent. The separate boot collector does not use this CLI.

## 2026-12-26 21:24:59 UTC+08:00 · Batch iOS cache discovery and reuse live Unicorn page lookups

Read contiguous dyld metadata from a bounded prefix and batch the validated member table. Keep checked file reads for fields crossing the prefix. On cache faults, reuse the insertion position and the live page node for protection lookup. Write the syscall result and carry together, preserving X1 when the trap has no second result. The same paths serve Phase 5A and Phase 5B.

The 69 cache tests include a cross-boundary table and truncated mapping. All 39 runtime tests, both thread checks, the shared launcher, seven Phase5Infra groups, six SystemBoot groups and real Calculator and FileManager scenarios passed. Checked window and data isolation, concurrent cleanup, restored editing, cancel and UTF-8 save.

Recorded 70 measurements in docs/ios-startup-24C69.csv and recomputed the tables in docs/ios-startup.md. Native system discovery fell from 101.0 to 93.2 ms. One 5A pair reached both verified images in 24.72 and 19.68 seconds before budget exits. Default scheduling gave +17.5 percent for Calculator and -7.5 percent for FileManager. The four affinity-controlled pairs had median changes of -0.8 and +1.9 percent. These results do not establish a consistent first-frame gain, a faster translator or complete SpringBoard startup.

## 2026-12-27 00:06:18 UTC+08:00 · Reuse WSM desktop buffers across synchronous presentations

Copy active BGRA rows directly from the validated IOSurface into private storage, using one contiguous copy when the stride matches. Guest aliases remain writable. Keep cursor storage separate. Move the Vulkan output to the window thread and return the same allocation after DXGI presentation for statistics, capture and reuse. This saves two full-frame CPU copies per packed desktop frame. The presenter retains two frame buffers between submissions (about 15.8 MiB at 1920 × 1080). Vulkan submission, readback and the D3D12 fence remain synchronous.

All 37 IPC and 6 display library tests passed in debug and release with WSM_REIMS_DLL, including Vulkan-to-DXGI readback. Added coverage for offsets, padding, guest mutation, buffer identity and invalid frame length.

A temporary release microbenchmark compared the old mapping copy plus row packing with snapshot_bgra on a prefilled 1920 × 1080 packed surface. One warmup and five measured ABBA rounds used 20 snapshots per batch with black_box on the inputs and outputs. Median batch time per frame across ten batches per version fell from 5.295 to 0.363 ms. This isolates CPU snapshot preparation and excludes the window handoff, GPU work and end-to-end frame pacing.

## 2026-12-27 00:13:46 UTC+08:00 · Separate Unicorn dispatch diagnostics from iOS startup timing

Record the residual emulation interval, waits, process CPU and peak commit when the benchmark first observes a real UIKit submission. Separate diagnostic dispatch runs by input identity and validate the complete counter shape. Sampling Windows process counters beside the guest clock makes host scheduling effects more visible. The process counters include creation and observer delay.

Five offline parser and comparison tests passed. A diagnostic baseline on 24C69 observed roughly 15.4 million indirect branch lookups before Calculator submitted and 32.6 million before FileManager submitted. Both runs reported zero unwound translations. These instrumented runs are separate from the latency comparison.

## 2026-12-27 00:27:42 UTC+08:00 · Emit x64 Unicorn entry polls directly and keep permanent budgets out of hook tracking

The iOS engine binds its permanent poll before translation. This removes an invalidation record per translated block while preserving independent Unicorn hook removal. The x64 emitter charges both counters directly at TB entry and publishes the full A64 PC before a slow poll. Windows ARM64 uses the portable IR sequence. Phase 5A and 5B share the budget, callback and stop logic.

Added a test to the native host test build for individual and simultaneous counter overflow, stop PC above 4 GiB, register state, removable hooks and reuse. It passed with 14,000 CMP and branch combinations, the shared TLB and synchronous and asynchronous stop checks. All 39 runtime, 69 cache, two arm64e thread, 107 Phase5Infra and 83 SystemBoot tests passed, along with the shared Darwin launcher and the real 24C69 Calculator and FileManager window scenarios. Cross-compiled the Windows ARM64 archive. No native ARM64 execution was available.

The 48 app measurements in docs/ios-unicorn-86aab0d.csv include a pilot and all sequential and paired trials. In four concurrent pairs translation fell by a median 19.9 percent for Calculator and 17.4 percent for FileManager. Process CPU and peak commit also fell in every pair. First submission changed by -8.7 and -6.1 percent within pairs but +19.7 and +20.9 percent across sequential medians under variable background load. The synthetic replay showed no reliable warm execution gain. Corrected the earlier Calculator lookup sum to 15,366,622. See docs/ios-startup.md for the measurement boundaries and variation.

Both 5A collectors verified launchd and the two target images in a single comparison. The last target was observed at 12.00 s on A and 10.00 s on B. The baseline stopped at its time limit and B at the instruction limit, both with exit 125 after verification. This is not a full home screen test.

## 2026-12-27 00:31:15 UTC+08:00 · Combine iOS Metal drawable rendering and Vulkan readback

The translated iOS application path previously waited for a resident render and then submitted a separate readback for presentation. Hint when the final encoder creates a private BGRA attachment for its drawable. Encode the copy in the same command buffer, publish the staged data only after successful completion, and consume it once for the matching handle. A write, release, new render or competing read invalidates the cached result. Imported shared surfaces stay on their existing path. The iOS application host uses Direct2D here. The system compositor uses D3D11 and DirectComposition. Neither requires D3D12 changes.

Added a translated Metal benchmark and recorded 16 runs in docs/ios-metal-24C69.csv. The same host and firmware ran both variants. Median guest throughput rose from 463.74 to 561.64 FPS and host paints from 457.56 to 504.54 per second. Paints per 600 commits fell from 593 to 539 as Windows combined updates. The 390 × 844 clear-only test measures throughput on an isolated desktop, without measuring physical display refresh or general application FPS.

All seven GPU tests passed, including repeated, interleaved and overwritten readback with padded and aligned rows. The system GPU process and BootPanel DirectComposition integration tests also passed. The Vulkan backend reported its existing device color conversion precision warning. The pixel checks passed.

## 2026-12-27 02:12:05 UTC+08:00 · Present iOS Vulkan drawables through shared textures and D3D12

Use a host-only pool of up to five D3D11 NT textures on the Vulkan adapter. The pinned Vulkan runtime supports this handle type. A new optional bridge export copies a resident BGRA texture directly to the shared allocation. Fuse this copy with a hinted final render pass, or snapshot the GPU target separately at presentation. Retain explicit readback for capture and compatibility. Both application drawables and system IOSurface tickets can use the new D3D12 queue and DXGI composition swap chain. Vulkan completes before publication and D3D12 fences protect allocator and texture reuse. CPU-backed UIKit remains unchanged.

Verified the x64 host and release DLL, all seven GPU tests, module boundaries, GPU worker and hidden window integration. Pixel checks covered invalid handles and dimensions, interleaved snapshots, source release and twelve alternating fused clears. The system panel switched between GPU and CPU frames and returned to D3D12. The existing Vulkan color conversion precision warning was present and pixel checks passed.

Recorded 16 trials in docs/ios-d3d12-24C69.csv. Against the 948c444 DLL on the same host, the 390 × 844 translated clear benchmark rose from 387.93 to 731.89 guest commits per second and from 373.30 to 681.03 window paints per second. All 4,464 new-path paints reported D3D12 and zero CPU upload. A separate run of the final default executable reported 522 of 522 D3D12 paints. No game FPS or physical refresh rate was measured.

## 2026-12-27 02:30:01 UTC+08:00 · Reduce shared Unicorn return misses and x64 block entry overhead

Expanded the A64 word-indexed jump cache with proportional PC folding and retained page-range invalidation. This costs 256 KiB per x64 CPU. Limit code-page write-protection checks to populated MMU modes including their victim entries. Shorten x64 budget and exit checks by two bytes per block with accumulator ADD and TEST. Phase 5A and 5B use one engine.

Separate dispatch profiles showed RET fallback counts down 9.5% in Calculator and 12.9% in FileManager. Eight pairs on logical processors 10 and 11 showed median visible time down 1.2% in Calculator and up 1.0% in FileManager. The latter split four wins and four losses. Recorded all trials and limitations in docs/ios-startup.md and docs/ios-dispatch-948c444.csv.

Passed x64 budget, 14,000 comparison cases, shared TLB, exit tests, Kernel runtime and cache, arm64e threads, Shared, Phase5Infra, Phase5A-iOS and Phase5B-iOS including 18 Rust tests and real Calculator and FileManager scenarios.

## 2026-12-27 02:35:24 UTC+08:00 · Trace Metal tap delivery and record Phigros chart and audio controls

Timestamp queued taps, guest delivery, subsequent Metal capture and first accepted mixed write on one monotonic clock. Add repeatable tap scheduling and account for queue backpressure while verifying delivery. The rebuilt x64 host passed a real Phigros smoke capture with an extra drawable while input drained. All five Metal evidence tests and the full Phase5Infra suite passed.

Played Bonus Time EZ 3 in isolated Phigros homes on both Unicorn builds. Across 61 approximate note pairs the median captured effect changed from 66.04 to 61.31 ms and score feedback from 129.87 to 125.38 ms. The guest poll and visible effect bound judgement. Detailed methodology and selection limits are in docs/ios-startup.md.

Compared against a no-input chart and repeated with in-game music reduced and hitsounds enabled at maximum. All 82 reduced-music windows matched scaled control peaks within 0.0000255. No separate hit onset was identifiable. Preserve the distinction between endpoint transport and actual sound. Only numerical measurements are committed.

## 2026-12-27 12:44:38 UTC+08:00 · Restore desktop input on shared Metal drawables

The Windows event handlers discarded mouse, pointer, wheel, keyboard shortcut and character input whenever an application used a shared GPU texture. Input needs the viewport and guest queue, so accept any nonempty frame while preserving focus, bounds and shutdown checks. Keep GPU display and CPU rendering paths unchanged.

Rebuilt the x64 host and relaunched Phigros in window mode. Added a hidden-window regression for a resident Metal frame with no CPU pixels. It checks letterbox rejection, normalized mouse down, drag and release, keyboard text and shutdown. The desktop input, pointer, input and module checks passed. This restores UIKit input delivery without assigning game-specific keyboard controls.

## 2026-12-27 13:00:16 UTC+08:00 · Correlate Metal bridge costs, guest CPU samples and Windows paints

Added opt-in IUWP_PROFILE_FRAMES instrumentation to the common Unicorn execution path. Correlate Metal submissions with command costs, translation, scheduler waits, traps, TLB fills, guest pages and first successful Windows paint. Reuse the existing poll cadence and Darwin trap names. Keep ordinary startup measurements isolated. Added an offline JSON, CSV and interactive HTML inspector and regression coverage for timing boundaries, skipped frames, repainting and HTML escaping.

Ran Phigros on a private desktop with copied data and menu navigation only. The 80.039 s D3D12 sample contained 1,887 intervals, 23.58 FPS and 59 intervals over 67.09 ms. All outliers were in the first 10.76 s. Guest execution contributed about 75% of the mean increase. See docs/ios-frame-profile.md and docs/ios-idle-021bc45.csv. A separate capture verified 光 HD 7 at zero score and sampled the additional long-trap labels. It overlapped tests and is excluded from the window timings. Bridge wall times do not measure physical GPU execution or scanout.

Rebuilt the x64 host and passed Phase5Infra, Kernel, Shared, Phase5A-iOS, desktop input, pointer, IPC input, GPU worker and D3D12 panel checks. The GPU worker required the release bridge DLL environment setting. The panel test retained its known color precision warning. Verified the report selector in a Node DOM stub and reconciled the stage totals for all 1,887 rows.

## 2026-12-27 13:14:06 UTC+08:00 · Defer resident color shadows and reuse Mach transfer storage

P0 removes blank CPU texture uploads by clearing the first load in the render pass. Preserve stored contents and materialize a stable shadow on CPU access. Walk contiguous page permissions in order and reuse bounded Mach transfer buffers while passing only initialized spans. Add a per-process WDDM engine sampler and tests for overlapping engines, resets and missing intervals.

Phigros 光 HD 7, same copied home, 80 s window with no gameplay input on Intel Arc 130T. Baseline e30f4da to P0 measured 21.40 to 31.76 FPS, P95 interval 63.74 to 44.22 ms and median TLB fills 2646 to 247. WriteAspect fell from 3686400 bytes per interval to zero. 3D engine busy time fell from 8.01 to 4.93 ms per interval. Kernel, Shared, Phase5Infra, six profile cases and seven GPU tests passed, including zero load and scissored preservation.

## 2026-12-27 13:21:58 UTC+08:00 · Use precise guest wake deadlines and extend persistent Metal buffer uploads on demand

P1 arms a scheduler-local high-resolution Windows timer alongside the IPC wake event. Preserve cancellation checks, service and child waits, and the existing timeout fallback. Track the valid suffix of persistent stage storage during a command buffer. Check a changed suffix, a later lower offset, CPU writes and blit invalidation in the render-pass fixture.

Recorded 80 seconds of Phigros 光 HD 7 without note input. Excluded an earlier menu-only attempt and verified song, difficulty and zero score in the measured window. Reconciled 240 per-second rows in docs/ios-idle-e30f4da.csv against the frame and WDDM summaries. See docs/ios-frame-profile.md for the comparison. Corrected the rounding of the P0 3D cost using the unrounded sample. P1 averaged 48.98 FPS with 0 intervals above 50 ms and 24.61% 3D busy time. Stage bytes were unchanged on this chart. The dominant change from P0 was scheduler wait. All versions logged the Unity JobTempAlloc shutdown warning.

Rebuilt the x64 host, Metal plugin and render fixture. Passed seven GPU cases, arm64e plugin load on 24C69, IPC input, pointer, desktop input, GPU worker, D3D12 panel, Phase5A-iOS system regression, Kernel, Shared, Phase5Infra and Phase5B-iOS Calculator and FileManager. The separate macOS volume test remained environment-gated.

## 2026-12-27 13:55:08 UTC+08:00 · Measure effective scheduler deadlines and Vulkan command spans per frame

Record bounded scheduler requests and separate early wakeups from overruns. Use the existing render and copy completion handlers to read hardware timestamps without another wait. Expose optional spans and wake totals in the frame inspector without double counting host time. Rebuilt the host and release bridge. Verified separate render and copy spans in a Phigros window and passed seven synthetic profiling cases including grouped and combined submissions.

## 2026-12-27 14:01:46 UTC+08:00 · Coalesce overdue display pulses and fuse separate layer presentation with rendering

Keep a monotonic full-rate link schedule and carry at most one pending pulse over a long callback. Retain preferred lower rates and UIKit scrolling behavior. Mark CAMetalLayer textures at acquisition so the common Vulkan path can batch render and copy even if the app presents later. Verify the pool drops a stale prepared image on a second pass and a CPU upload.

Matched 80 s Phigros 光 HD 7 windows measured 31.38 to 58.27 FPS and 37.22 to 19.72 ms P95 with GPU timing on. No sustained 60 FPS yet. See docs/ios-frame-profile.md and docs/ios-idle-309d906.csv. Verified seven GPU cases, the worker and D3D12 panel, three display link and paging cases, arm64e plugin, input checks, Kernel, Shared, Phase5Infra, Phase5A-iOS and Phase5B-iOS Calculator and FileManager. The existing color precision notice and Unity shutdown warning remain.

## 2026-12-27 14:05:35 UTC+08:00 · Batch frame diagnostics and correlate worker cycles with GPU outliers

Keep the opt-in emulator trace bounded and write it at frame boundaries. Capture thread cycle readings, write time and processor snapshots. Keep missing and nonconsecutive measurements blank in HTML and CSV. Rebuilt the host and passed eight profiler tests, Phase5Infra, Shared, Kernel, display-link and paging probes and seven GPU tests.

A third Phigros 光 HD 7 idle window measured 58.00 FPS over 80 s. Of 61 intervals longer than 25 ms, 38 had a GPU span over 4 ms. Buffered worker writes averaged 0.028 ms in this group. Processor changes were common in both fast and slow intervals. No CPU affinity or power changes were justified. See docs/ios-worker-b9d3f29.csv for actual coverage and docs/ios-frame-profile.md for limits.

## 2026-12-27 14:17:51 UTC+08:00 · Allow full-rate application display links to run without a software cap

Set IUWP_UNCAPPED=1 using the existing --guest-env option to schedule full-rate application links on the next event-loop turn. Keep monotonic media timestamps, the physical refresh duration, lower rate requests, background suspension and UIKit scroll pacing. Preserve default behavior without the option. Run the display link test under both modes and reschedule the slow client relative to its actual first callback. Both probes passed.

The initial uncapped 80 s Phigros 光 HD 7 sample still measured 48.73 FPS with zero scheduler wait. Performance was limited by execution and the render path. The display reported 60 Hz. No system settings were changed.

## 2026-12-27 14:23:59 UTC+08:00 · Group compatible Metal draws and compact guest binding snapshots

Track active stage bindings in sorted bit masks, maintain serialized sizes during binding, and reserve aligned deferred storage per draw. Reuse one Vulkan render encoder for consecutive compatible draws, sharing the code between resident and readback paths. Split at attachment, slot or clear boundaries. Expanded the sparse buffer fixture to cover rebinding, inline replacement and removal. The extra aliases increased requested bytes as expected while the shared upload remained 8192 bytes.

Passed seven GPU cases, the arm64e plugin load, GPU worker and D3D12 panel, Phase5A-iOS, Phase5B-iOS Calculator and FileManager, Phase5Infra, Kernel and Shared. The existing D3D color precision notice and Unity shutdown warning remain. Measured 48.73 to 54.83 FPS in matched uncapped 720p Phigros windows and 62.94 FPS at 360p. Each ran the same chart for 80 seconds without note input. See docs/ios-frame-profile.md and docs/ios-uncapped-a6de08d.csv.

## 2026-12-27 14:46:09 UTC+08:00 · Pipeline shared Metal drawables and defer resource destruction

Add an opt-in application GPU path that retains one copied pass in flight so guest execution can overlap Vulkan. Keep the shared guest command-buffer code and the system GPU fallback. Join before dependent operations and desktop composition, track completion by ticket and retire released handles before their physical destruction. Correlate hardware timestamps across submission boundaries.

Passed nine profile cases, seven GPU cases, the 600-frame queued wait benchmark, the D3D12 panel including failed draws, system plug-in and worker, four display and paging tests, Phase5A-iOS, Phase5B-iOS Calculator and FileManager, Kernel, Shared and Phase5Infra. The existing device color precision notice remains. Phigros 光 HD 7 ran without note input for 80 seconds per variant. Matched native rendering rose from 46.58 to 84.19 D3D12 paints/s. The separate 1920 × 1200 client reached 85.91 paints/s with four intervals above 33.33 ms. See docs/ios-frame-profile.md and docs/ios-native-070b0a0.csv for scope and limitations.

## 2026-12-27 15:04:30 UTC+08:00 · Decode compressed Metal samples on the shared Vulkan host

Store ASTC LDR and PVRTC1 mip chains as compressed blocks through guest transfers and blits. Decode on first sample in the common host path, preserve sRGB sampling and crop padded PVRTC mips. Keep the limited Apple1/Apple2 texture compatibility profile opt-in through IUWP_COMPRESSED_TEXTURES=1 because family queries also cover capabilities beyond texture sampling. This does not implement all features of those GPUs.

Two Rust color and edge tests and eight GPU bridge cases passed. Phigros reached the same 光 HD 7 chart at 1920 x 1200 with no Unity texture decompression warnings. The worst interval entering chapters was still 5694 ms. The menu continued to wait on intermediate passes.

## 2026-12-27 15:14:42 UTC+08:00 · Group dependent Metal passes and preserve final drawable snapshots

Record bounded resident pass groups in the shared Vulkan client. Flush on visibility boundaries and writes to bound buffers. Track BGRA dimensions independently of early snapshots, so repeated writes to one drawable can share the final queued copy. Enable grouping with IUWP_BATCH_PASSES=1. Keep this and compressed texture compatibility opt-in.

Nine GPU tests passed including grouped pixel equivalence, explicit drains and readback ordering. The updated D3D12 panel passed intermediate and unhinted drawables. Rebuilt the system GPU bundle and passed the GPU worker, Phase5A-iOS, Phase5B-iOS Calculator and FileManager, Kernel, Shared and Phase5Infra. Existing device precision and host initializer warnings remain.

Compared six Phigros runs at native drawable size. In the 1:1 pair title, chapter and selection throughput changed from 29.98/14.55/24.18 to 55.23/17.32/32.71 FPS. Chart throughput fell from 90.97 to 88.27 and selection P95 worsened. Stable 60 FPS in menus remains open. See docs/ios-frame-profile.md and docs/ios-menu-df36bdb.csv for the transition markers, alternative window results and CPU costs.

## 2026-12-27 16:43:36 +08:00 | 从 IPSW 补齐 Phase 5A 服务程序

按 24C69 D27AP 的原始 launchd.plist 动态枚举 738 条 LaunchDaemons、836 条 AppExtensions 和 16 条 AppRemovalServices。先比对系统版本与作业数据库，再从 OS、SystemOS、AppOS 补入独立测试根。提取器增加可选的缺失路径报告和有大小限制的 Deflate AppOS 随机读取，保留默认严格行为。未改固件数据库或停用作业。

原根仅 38/725 个守护程序路径存在。新根 build/full5a-24C69 有 717/725 个，全部类型共 1569/1577 个不同路径通过 Mach-O 头检查。另 8 个路径在三卷均未找到，详见 build/full5a-populate.log，提取工具按设计返回非零。Go 固件与 AEA 测试、3 个 Python 路径测试通过。基线 build/full5a-baseline-20261227-163514 运行预算耗尽，退出 125，未确认画面。仍需验证补全后的实际引导。

## 2026-12-27 16:52:52 +08:00 | 补入服务包元数据与 lockdownd 动态库

在独立的 build/full5a-bundles-24C69 根中补充程序及其上层 bundle 的 Info.plist 和 CodeResources。按首轮完整根的 OS_REASON_DYLD 记录核实 libramrod.dylib 位于 SystemOS 卷，并按实际挂载路径提取。核对 2703/2715 个支持文件，仍有 8 个程序路径缺失，未屏蔽作业。Python 4 项测试通过。待用新根复测。

## 2026-12-27 16:53:12 +08:00 | 扩展 Phase 5A 可选进程预算并分批等待 Windows 句柄

新根实测 child-table-full=63/63 阻碍 logd、notifyd 等服务初次派生。将可选上限设为 128，保留原有默认值及作业对象限制。为消息事件留出等待槽，多余子进程由调度器每 10 ms 内重新轮询，退出时分批等待。验证 59 个 Phase 5A 离线测试及 x64 codesign 测试通过，覆盖 128 个工作槽填满、拒绝超额和回收再用。仍需实机复测，内存用量随工作进程数增加。

## 2026-12-27 16:56:33 +08:00 | 按固件身份匹配无线、附件、mDNS 和传感器服务

对照 24C69 的 launchd 作业、master.passwd、group 和 Mach-O CodeDirectory，补充四个服务账户的十个固定目标。共享账户在 exec 时逐项匹配可执行路径和签名标识，编译期检查同账户附组策略一致。保留受信代理、父进程、系统签名与组限制。新增同账户错配、标签替代签名及越界附组拒绝测试，x64 codesign 通过。

上一轮 64 进程启动超时，期间为预备下一轮创建的硬链接可能干扰后段文件打开，随后新宿主也遭遇单链接检查。现已将 5062 个共享文件复制为独立文件，核对新根没有多链接文件，不修改 VFS 校验。

## 2026-12-27 17:00:49 +08:00 | 同步 Phase 5A 服务代理与 IPC 审计账户

复跑定位到宿主识别新增账户后，IPC 的独立列表仍拒绝切换。为 25、65、278、300 增加受信代理的两步降权和队列审计测试，拒绝跨账户、非代理与重复切换。IPC 37 项与桥 36 项测试通过。独立宿主目录为 iNT/build/full5a-host-ipc。上轮复跑仍因发往 63303 的 Mach 消息返回无效权利后 libxpc 中断，未见画面。

## 2026-12-27 17:04:49 +08:00 | 保留服务交接时尚在本地排队的 Mach 发送引用

两轮新宿主均在交接端口 3603 时遇到两个在途引用和一个服务观察者，随后 libxpc 因 MACH_SEND_INVALID_RIGHT 触发断点。允许受观察的可移交空接收端在仍有可用发送别名时转移，立即发送和重试都检查剩余引用。加入真实桥回归，拒绝一并消耗最后发送引用，核对队列中发送权交付后仍能向新接收方发消息。x64 trust_ports 通过。待复测完整引导。

## 2026-12-27 17:08:16 +08:00 | 处理服务双状态 Jetsam 限制及独立 Conclave 内存字段

原版 routined 和 magicswitchd 在 0x800c 组合下被拒。按 XNU spawn_internal.h 和 kern_exec.c 核实 active/inactive fatal 标志，同时要求两个显式正上限，继续使用已有状态切换账本。对带有已校验非空 Conclave 标识的 iOS 27 系统服务，按 0xb4 后两个崩溃字段、两个 kqueue 限额和最后标量的布局读取 0xc4，记录独立硬件内存限额。宿主没有 ExclaveCore 分配，不挪作服务普通内存额度。x64 codesign 测试通过，包括不同内存上限、无效参数与旧布局。实际服务引导待复测。

## 2026-12-27 17:38:13 +08:00 | 补齐 24C69 服务和扩展依赖的四个独立框架

核对原版程序的 Mach-O 加载命令与 4822 个共享缓存条目，分别在 OS 和 SystemOS 找到 SiriTTSTraining、TextToSpeechKonaSupport、iWorkImport 与 DeviceRecoveryBrainSupport。按对应程序及挂载位置补充框架和可用元数据。5 项离线测试通过，真实 IPSW 新增 8 个文件，支持文件覆盖 2711/2725。复查仍有 6 个直接依赖在三卷同路径未找到，另有 8 个作业程序缺失，保留真实缺失报告。

## 2026-12-27 17:40:20 +08:00 | 支持独立 Conclave 限额和 launchd 服务端口限流标记

上轮实测 cameracaptured 通过 xpcproxy 换映像时携带 0xc4 标量但没有新标识块。按 XNU kern_exec.c 将服务限额独立读取，保留标识块检查。实现 MACH_PORT_SERVICE_THROTTLED 属性写入，要求现有服务接收权，更新服务标签，保留队列上限和 launchd 的重试调度。补充普通端口拒绝、短参数、设置与取消及发送权交接回归。x64 宿主编译成功，codesign、trust_ports 默认、--service-bootstrap 与 --boot-statuses 全部通过。上一轮 72 进程测试未产出最终报告，不作为启动成功依据。

## 2026-12-27 18:04:30 +08:00 | 校验 Phase 5A 同帧 RTX 3050 窗口直显与三分钟预算

先前 88 进程全服务测试只核实了 13 个目标中的 11 个，104 进程测试也没有出画面。按新的优先级暂停扩大服务范围。历史 f205161 的 171.641 秒欢迎页和 848a48b 的 GPU 主屏是两次不同测试。新增独立检查器，要求开启 IUWP_BOOT_CAPTURE_CONTRAST=1，核对同一 PID、版本、令牌、表面、序号及适配器 LUID 的 GPU 零上传提交和窗口 tick。只接受小于 180000 ms 的记录，仍需目视确认内容。三组单元测试通过，包括超时、缺记录、错帧和 CPU 回退反例。

## 2026-12-27 18:22:55 +08:00 | 拆分首次启动的 BGRA8 显示偏好与主屏预置

历史 GPU 宿主重放 185 秒无图。隔离编译的 2ba20eb 在 pkd2 根遇到 launchd 中止，换 home4 根后 240 秒仍无图。历史主屏配置会同时设置 CAEnableDeepFramebuffer=false 和跳过 Setup。新增 --prepare-bgra8 只在新数据卷写入该显示偏好，以便单独验证高位深纹理探测与首次启动的关系，保留向导、迁移和系统服务的原状态。原有默认和主屏模式不变。60 项采集器测试通过。原 GPU DLL 已备份到 build/regression-2ba20eb/wsm_reims-gpu-u.dll，配套版本已按锁文件重编。

## 2026-12-27 18:32:03 +08:00 | 在窗口取帧前保留首次 GPU 诊断截图对应的帧

2ba20eb 使用新 GPU 库与 home4 的首次启动默认模式在 185 秒未出图。仅添加 --prepare-bgra8 后，build/phase5a-regression-2ba20eb-home4-bgra8-run-20261227-102606Z 在约 167 秒获得状态栏与信息按钮，正常关窗退出 0。但首帧 D3D12 初始化期间，单槽队列从序号 1 跳到 15，截图的序号 2 没有对应 window-scanout，因此未通过。改为在待取帧带有 GPU 诊断截图标记时短暂释放锁等待窗口取走，上限两秒，普通帧仍可合并。保留原验收条件。

## 2026-12-27 18:37:44 +08:00 | 固定 24C69 首次启动 RTX 3050 同帧回归基线

本地标签 baseline/24c69-rtx3050-180s 以 2ba20eb 为父，宿主仅叠加 08b3cb7 的窗口队列修复。build/phase5a-regression-2ba20eb-capture-home4-bgra8-run-20261227-103231Z 的主截图与窗口均为 PID 17、version 34、token 8、surface 5、sequence 8。计时 4227312 − 4063921 = 163391 ms。RTX 3050 Laptop GPU，D3D12，upload=0，正常关窗退出 0。辅助截图序号 6 并未上屏，验证器改为严格核对实际主图哈希、同帧身份和原明暗阈值。正例通过，丢帧旧轮拒绝。目视有状态栏、信息键和手势条，无欢迎文案，未验证上滑、主屏或完整服务。仅限断网、缺失任务禁用、BGRA8、新数据卷、64 进程、时钟除数 4。12 个关键服务验证通过，applekeystored 映像未验证。使用 iNT/.venv/Scripts/python.exe iNT/tests/boot_24c69.py build/新目录 复测，出图后正常关窗。脚本锁定本地固件和运行文件哈希，不提交固件或二进制。

## 2026-12-27 18:42:59 +08:00 | 按 launchd 标签从 IPSW 分批补入服务并验证 powerd

增加可重复的 --launch-daemon，仅提取对应服务和配套文件，未知标签直接报错。6 项测试通过。以新副本 build/regression-24C69-powerd 加入 com.apple.powerd，另从 24C69 IPSW 执行新筛选器，三个文件哈希均吻合。build/phase5a-powerd-01 中 PID 14 进入 powerd 映像，关窗前仍在事件循环，没有重启。RTX 3050 D3D12 零上传 163234 ms，正常退出 0。包含脚本的运行前固件哈希校验约 188 秒。powerlog、OSIntelligence 等依赖仍有查询失败，尚未验证实际电源管理行为。

## 2026-12-27 18:49:30 +08:00 | 为无帧回归保留失败报告并隔离电源日志服务组

build/phase5a-powerlog-02 从 powerd 副本另加 PerfPowerServices、powerlogHelperd 和 PerfPowerServicesExtended 后未出图，退出 125。扩展程序五次进入目标映像，前四次退出 0。未见 helper 启动，尚不能断定无帧根因。保留上批通过的副本。为后续测试补上无帧时的 regression.json，记录错误、固件摘要和采集器退出码，仍返回失败。四项回归检查器测试通过。

## 2026-12-27 18:55:26 +08:00 | 记录 24C69 服务回归边界与最后通过的 powerd 副本

从第一批副本单独补入 PerfPowerServices，build/phase5a-perfpower-03 中确认 powerd 和 PerfPowerServices 均进入目标程序，未观察到反复重启，但仍未见首帧，电源日志的 XPC 服务查询有失败。保留 build/regression-24C69-powerd 为当前通过的开发副本，两组未通过的测试根独立保存，不提升为基线。复核采集器 60 项、回归 4 项和固件服务 6 项测试全部通过。

## 2026-12-27 18:58:28 +08:00 | 按固件服务清单核验实际启动的守护进程

为 24C69 的回归采集器启用 --track-installed-daemons，按 launchd.plist 中无冲突的标签与路径关联启动、代理、目标映像和 dyld 注册。排除 PID 重复的启动记录，保留原始关键服务列表和图像验收条件，避免把已复制但未启动的服务误报为已验证。61 项采集器测试通过，包括仅代理、错误映像、按需未启动及固件路径不能覆盖原始验收目标。

## 2026-12-27 19:04:25 +08:00 | 按固件清单单独补齐扩展和应用卸载程序

增加与 --launch-daemon 互斥的 --extensions-only。以通过的 powerd 根为副本，直接提取 24C69 的 AppExtensions 836 项和 AppRemovalServices 16 项，852 个可执行路径均通过 Mach-O 头检查，原副本仅 5 个。配套文件 2188/2190，HeartRhythmAlgorithms 的 Info.plist 和 CodeResources 未在三个卷中的对应路径找到。另核对六个先前未解析的动态库，三卷均无对应独立文件。7 项筛选测试通过。文件就绪不能证明扩展被实际调用。

## 2026-12-27 19:09:19 +08:00 | 隔离测试修改后的宿主并保持 GPU 和 IPC 版本锁定

通过 --candidate-runtime 从单独目录启动变更后的宿主。仍核验原 GPU 插件、WSM 和 IPC 文件的哈希，在报告记录实际测试的宿主哈希，并比对采集结果。保持原基线目录不变。5 项回归单元测试通过。扩展组 build/phase5a-extensions-05 在 240 秒无图，已确认 powerd、SpringBoard 和 backboardd 的映像，尚未通过启动验收。

## 2026-12-27 19:10:10 +08:00 | 支持固件后台守护进程的调度类型 0x500

电池和温控组从 24C69 补入 11 个程序，build/phase5a-energy-04 中 batteryintelligenced 有五条明确的 spawn-type=500、spawn-launch=1 被 process-type 拒绝。对照本地 XNU spawn_internal.h 的 DAEMON_BACKGROUND，补入系统服务调度类型，映射为 Windows BELOW_NORMAL_PRIORITY_CLASS，同样要求系统服务启动凭证与引导端口。仍拒绝应用使用该类型及未支持的驱动类型。基于标签宿主仅叠加该修复，隔离构建哈希 564AEE0D14D31FB7E3DD971778CDC99DF90A73203F6E244D2B72998E3DA4BB29。codesign 验证通过，拒绝损坏副本。

## 2026-12-27 19:15:55 +08:00 | 验证 powerd 与电池服务同帧启动并增加指定服务验收

build/regression-24C69-battery06 仅从原版 IPSW 向 powerd 根增加 batteryintelligenced。根哈希 7af444cc68fb1bf118ef230ffb4d51c25ec0b1e21fafefe39fcd991cc722357f，宿主为原标签加 f59ec0b 的两个 Darwin 头文件变更。build/phase5a-battery-06 证实 powerd 和 batteryintelligenced 均成功进入目标映像，后者 PID 36，后台类型 0x500 不再被拒绝。RTX 3050 D3D12 零上传 164281 ms，窗口退出 0。截图仅核实状态栏、信息按钮和手势条。增加可重复 --require-daemon 以便后续在画面验收外单独要求指定服务映像。共 74 项 Python 测试通过。未证明电池算法与电源 API 的完整行为。

## 2026-12-27 19:17:32 +08:00 | 隔离提取全部 LaunchDaemons 与应用扩展

新增 --daemons-only，保留固件中全部服务项与同一路径的多个标签，不改变 Disabled 等配置。不额外加入扩展，以便隔离之前 lsd 扫描 679 个扩展目录的启动开销。原有默认仍处理三个服务表，按标签和扩展选择保持独立。8 项固件测试通过。

## 2026-12-27 19:20:21 +08:00 | 支持保留固件原始任务策略的扩展服务回归

新增 --expanded-services，仅用于独立系统根和独立宿主。锁定扩展身份映射的 IPC 二进制，启用 104 进程并保留原版 launchd 策略，不写入缺失任务禁用列表。原 64 进程基线、RTX 3050 同帧与 180 秒验收条件不变。7 项回归单元测试通过。

## 2026-12-27 19:29:28 +08:00 | 扩展启动共享文件元数据容量并按文件身份索引

扩展扫描 05 轮出现 235 个暂存目录 fchown 和两个 LaunchServices 缓存创建 ENOSPC。BootMemory 中一次启动最多保存 1024 个文件所有权记录，且临时目录删除后仍需保留打开句柄的身份。扩到 8192，使用进程间可共享的一基索引链，保留卷序号、完整 FileId 与创建时间的精确检查。所有插入仍在原有锁保护下。codesign 覆盖容量、碰撞、身份和签名，已通过。隔离编译 owners09，保留原版以便比较。

## 2026-12-27 19:29:30 +08:00 | 窗口无图时独立报告已核验的系统服务

第 07 轮实际启动 powerd、batteryintelligenced、thermalmonitord 等，画面未通过。第 08 轮从 battery06 副本按原版 launchd 清单提取 738 项守护服务，725 个路径中 717 个存在，617/629 个辅助文件在位。104 进程上限下确认 104 个服务映像，未出图。将 requiredImages 与画面验收解耦，使无图时仍记录真实映像结果。7 项回归测试通过。

## 2026-12-27 19:36:04 +08:00 | 解析系统服务的 Jetsam 重启行为提示并保留双状态内存限制

第 08 轮 audiomxd 九次在 0x8018 的额外启动属性被拒。对照本机 XNU spawn_internal.h 中的 POSIX_SPAWN_JETSAM_RELAUNCH_BEHAVIOR_MASK 0x30，仅为设置 Jetsam 的系统服务提取并记录提示，独立验证原有内存、调用者和其它标志。未实现硬件内存压力策略。三个提示值、未设置标志、未知标志及应用路径反例随 codesign 测试通过。第 09 轮扩展注册 2238 条 fchown 中 2233 次成功，5 次权限失败，日志无 ENOSPC，但超时前尚未写出 csstore，也未出图。

## 2026-12-27 19:48:26 +08:00 | 锁定电池回归的宿主、系统目录和必需服务

新增 --baseline battery，按第 06 轮通过记录锁定系统内容及宿主 SHA-256，沿用原有 GPU 和 IPC 文件哈希。拒绝混用候选参数，自动要求 powerd 与 batteryintelligenced 映像，避免遗漏检查。8 项启动回归测试通过，覆盖篡改、混用与有效重放路径。

## 2026-12-27 19:49:12 +08:00 | 记录服务分组提取及第 07 至 10 轮回归结果

第 10 轮沿用第 08 轮的全守护服务系统根，724 个受跟踪标签中有 105 个验证了映像。audiomxd 从九次启动属性被拒变为一次成功加载，未见重试。240 秒内没有合格画面，不能提升为基线。文档区分固定重放、按服务要求验收和扩展进程配置。

## 2026-12-27 19:53:27 +08:00 | 阻止已加载但发生崩溃的必需服务通过启动回归

第 11 轮从 IPSW 单加 audiomxd。三个目标映像都加载，音频服务 PID 32、50、52、53 均在 CoreFoundation+0x1c8630 触发 SIGTRAP，第五次到超时仍在等待。240 秒无图，未提升基线。按启动标签、PID 和先后顺序关联 launchd 致命信号，单次尝试去重，requiredImages 与 requiredCrashes 分别保留。正常 SIGTERM 不列入崩溃。启动证据 62、回归 9、固件 8 项测试全部通过。

## 2026-12-27 19:57:11 +08:00 | 记录电源模式服务复测和音频崩溃定位

核对第 03 轮失败副本哈希后复用为 regression-24C69-modes12，原额外文件保存在 build/phase5a-03-PerfPowerServices.saved。直接从 IPSW 提取 batteryintelligenced 和 powerexperienced，排除后者后哈希与第 06 轮完全一致。第 12 轮三个服务各一次加载成功，无信号退出，两个查找成功但后续响应未证实，超时未出图。用新解析器复核第 06 轮两个服务无误报，第 11 轮四次 SIGTRAP 均命中。本地共享缓存将返回地址定位在 _CFRetain+0x254，触发异常的私有函数名已隐藏，尚未证实根因。继续保留电池基线。

## 2026-12-27 19:59:44 +08:00 | 补齐电源根域的 IOKit 匹配、对象身份与通用通知注册

按本地 XNU RootDomain.h 和 IOMessage.h，复用已有 IOPower 路径的 IOPMrootDomain 端口，支持单项类名与名称匹配、类继承、名称和稳定注册表 ID 查询。保留电源状态兴趣注册，并支持 IOGeneralInterest。仍保持客体唤醒，不生成虚假电源事件。Windows x64 重编 trust_ports 后全部通过，含路径、匹配同一性、反例和通知权释放。未把这项兼容改动视为第 12 轮挂起的已证实原因。

## 2026-12-27 20:02:59 +08:00 | 为 24C69 的 powerd 提供实际电源状态查询

powerd 实际按 IOPMPowerSource 匹配，原先只会收到空迭代器。在已识别的 D27AP 系统中提供电源对象，按每次读取的 Windows 电源状态生成 XNU IOPM.h 属性，支持单项、整个字典、短缓冲回退和 OOL。未知属性不编造；本机接交流电、没有电池，省略容量百分比。只记录查询编号，不记录电源数据，暂不推送电源变化事件。trust_ports 实测通过桌面无电池、充电、未知值、溢出和两种缓冲交付。

## 2026-12-27T12:03:44+00:00 | 汇总 10、12 轮仍缺失的 spawn 目标

只读扫描 phase5a-daemons-10 与 phase5a-modes-12 的 startup.stderr.log 和全部 worker 日志，共 54 条 posix_spawn errno 2 记录、22 个去重路径；逐项检查 build/full5a-bundles-24C69，列出仍不存在的 13 个 guest 绝对路径至 build/phase5a-all15-missing-spawns.txt。未修改系统根或启动客体。

## 2026-12-27 20:04:53 +08:00 | 完整提取系统框架登记的 XPC 服务和配套资源

默认全量模式同时遍历 SystemLibraryTreeState 的 3591 个框架节点和 327 条 _serviceBundles 记录，保留原始注册关系与选择模式。24C69 三个卷合计提取前目录只含 1 个框架 XPC 目标，现有 327 个。共 1917 条登记、1903 个不同路径，1895 个 Mach-O 已验证，3707/3721 个辅助文件可用。8 个缺失程序涉及 9 条登记，提取器仍报告非零退出码。9 项测试通过。

## 2026-12-27 20:05:38 +08:00 | 将 24C69 直接启动的早期辅助程序纳入全量安装

全量对照显示 13 个 launchd 直接执行的路径不在原根目录。逐卷查询确认 OS 卷提供 11 个，已加入 D27AP 24C69 的全量提取。三个卷均未找到 /bin/sh 和 HorizonSetup。保持按标签、仅守护程序、仅扩展模式独立。10 项测试通过。全量目录核对 1928 条记录、1914 个路径，1906 个程序在位。

## 2026-12-27 20:05:58 +08:00 | 全量系统使用宿主支持的 128 个进程槽

全量包含守护程序、扩展、卸载服务、框架 XPC 和启动辅助程序。扩展测试沿用固件原生调度和按需启动规则，进程上限从 104 提至已验证的宿主容量 128，默认 64 进程回归和 180 秒画面门槛保持原样。9 项启动回归测试通过。

## 2026-12-27 20:07:01 +08:00 | 按原始登记路径提取全部启动配置

全量根先前只有 669/738 份原始 plist。对照 packed launchd 数据库，在 OS 卷逐一确认另外 69 份 LaunchAngels、NanoLaunchDaemons 和开发模式等配置。现在按实际选择的条目提取原始 plist，同步列出缺失的辅助文件。第 15 轮保持其启动时快照，结束后再加入暂存的 69 份。固件工具 11 项测试通过。

## 2026-12-27 20:10:31 +08:00 | 为原版 tzinit 提供时区数据和只读客体链接

第 15 轮全量启动在必需进程 tzinit 退出 78 后中止。原始日志缺少时区版本文件且 symlink 未实现。D27AP 全量提取加入 OS 卷 604 个时区文件（2026b）、扩展点列表及签名、前台端点清单和热管理参数。首次启动准备时区与 mobile 临时目录。系统数据中没有独立时区资产且原版数据确实存在时，向客体投影固定的系统数据集链接，采用 tzinit 自带的洛杉矶初始回退路径，不建立宿主链接。没有实现时区资产热更新或通用 symlink。已补入 69 份配置，83 项 Python 测试通过。

## 2026-12-27 20:14:39 +08:00 | 实现 tzinit 在共享客体卷创建和替换时区链接

第 16 轮已读出 OS 时区版本，但 tzinit 在缺少更新资产时会主动重建链接，静态投影导致只读错误。改为由客体 root 在启动共享内存中原子管理 zoneinfo、icutz 和 localtime 三个受限链接，支持创建、读取、lstat 和删除。拒绝未授权用户、错误目标及其它路径，不创建 Windows 符号链接。native_memory 测试通过，覆盖两个客体文件表共享状态、重复创建、删除、非法目标、只读数据访问及宿主无残留。

## 2026-12-27 20:21:23 +08:00 | 记录全量固件配置、三轮真实启动和电源状态调用结果

全量安装复核 738/738 份配置、717/725 个守护程序路径、852/852 个扩展与卸载程序、327/327 个框架 XPC、11 个辅助程序。跨组重复 AssetCacheLocatorService 去重后 1906/1914。第 17 轮 tzinit 动态创建链接后正常退出，powerd 和 wcd 的 2888、2889 电源查询成功。724 个跟踪标签中 102 个映像已验证，batteryintelligenced、powerexperienced 未触发。六类服务共 33 个 PID 收到 SIGTRAP，apsd 五个 PID 收到 SIGKILL；无进程表满，240 秒无图。保留原有基线。文档附重放命令与哈希。

## 2026-12-27 20:25:22 +08:00 | 从 24C69 恢复服务账户目录、热管理模型与框架资源

第 17 轮 thermalmonitord 找不到 D27AP-Info.plist，AppProtection 和 CoreDuet 等缺失框架数据。全量根已从同一 OS 卷再补 320 个资源，包括 51 个用户与 109 个组、热管理和电池模型、Core Data 模型和 Terminus 配置。新数据卷只导入哈希匹配的原版 DarwinDirectory 本地记录，补齐 11 个服务目录，保留原始卷只读。84 项 Python 测试通过，并用原版 43016 字节记录实测临时卷逐字节一致。尚余 8 个指定可执行路径、14 个辅助路径在三个卷均不存在。

## 2026-12-27 20:30:53 +08:00 | 在启动卷共享 chmod 权限并检查目录访问

原版 lockdownd、analyticsd、cfprefsd 等设置目录 0700 和文件 0600 时返回 ENOTSUP。为新建文件和目录登记真实客体所有者，在共享文件身份记录中保存 0000 至 0777。只有 root 或已登记所有者能改变模式，普通用户按目录搜索、修改和文件读写权限进行检查，保留只读固件边界，不修改宿主 ACL。特殊模式位仍不支持。重新编译运行 native_memory 通过，覆盖跨进程可见、改名后保持、目录禁止遍历与删除、拒绝越权 chmod 和截断、0000 模式及非 root 目录所有者。

## 2026-12-27 20:38:40 +08:00 | 全量提取匹配设备的 DriverKit 扩展和独立缓存

在 D27AP 24C69 全量模式下枚举 OS 原始 DriverExtensions，逐份读取 Info.plist 的 CFBundleExecutable，验证程序路径并提取原始签名资源、Wi-Fi 诊断配置和 DriverKit 框架元数据。12 个 dext 的程序和 CodeResources 都在位。SystemOS 卷的独立缓存为 33898496 字节，包含 66 个映像。共 1940 条记录，1918/1926 个程序及 4863/4879 个辅助路径在位。只完成部署，尚未证明驱动实际运行。85 项 Python 测试通过。

## 2026-12-27 20:45:40 +08:00 | 记录全量服务第 18 至 20 轮启动与 DriverKit 覆盖范围

按 IPSW 文件、进程镜像验证和首帧三个阶段分别记录。更新 1918/1926 路径统计、复现命令及固件和宿主哈希。第 20 轮在 RTX 3050 上超时，102/724 个服务通过映像校验，六类跟踪服务剩 8 次 SIGTRAP。保留 164.281 秒的 powerd 与电池基线。第 19 轮 remoted 重复自查询伴随线程 voucher 请求失败，作为待核实线索。

## 2026-12-27 20:49:37 +08:00 | 为 52 字节 XPC 握手绑定已登记的系统服务端口

原生测试先复现进程向自身监听器发送 w00t 后无法匹配接收权。现按消息编号和长度区分 w00t 与 wINt，两者沿用受保护端点、描述符、上下文及 WSM 服务身份检查。扩展本地和跨进程正反例，含两种长度错配、未登记服务和不同上下文。使用 all19 配套 IPC 库运行 trust_ports --service-bootstrap 和 --boot-statuses 通过。第 20 轮未复现前一轮 remoted 循环，尚不能把该问题认定为启动超时的根因。

## 2026-12-27 20:51:43 +08:00 | 在创建连接时同步本地监听器的发送权

第 19 轮 remoted 的两个端点在构造时已明确指定 6603，随后绑定和匹配均失败。原生测试复现局部 MAKE_SEND 只在进程内存在的情况。优先使用实际 WSM 发送权，只有本地仍持有可接收端口及发送权且桥上仅有接收权时才临时镜像一个引用，检查后立即释放。WSM 继续验证服务登记，发送别名不能进入补偿路径。修正开发时误拦跨进程别名的问题后，通过 --service-bootstrap、--boot-statuses 和 --hybrid-notify。

## 2026-12-27 20:58:22 +08:00 | 记录系统工作进程重定向到空设备的 Swift 致命错误

driverkitd 在 Errors.swift 的崩溃路径中向 fd 2 写入 272 字节。跟踪模式下仅在系统子进程向 /dev/null 一次写入完整 Swift Fatal error 行时保留诊断，限制为 1024 字节以内可打印 ASCII，保持客体原有写入与退出语义。Windows native_memory 通过，包括长行、非错误文本、缺换行、多行、控制字符、长度超限检查。

## 2026-12-27 21:04:35 +08:00 | 通过 IOKit 注册表根节点提供内核 CPU 架构

第 22 轮 driverkitd 明确报错 Could not determine running architecture。24C69 二进制的配置初始化路径使用 IORegistryGetRootEntry 和两个 CFNumber。新增 MIG 2827 返回稳定的独立根端口，两个 OSKernel CPU 属性与 HOST_BASIC_INFO 共用 arm64e 标志，以 32 位 OSNumber 序列化。trust_ports 默认测试和 --service-bootstrap 均通过，覆盖端口释放、错误请求、未知键、两种 CPU 子类型及缓冲与 OOL 两种回传方式。

## 2026-12-27 21:12:01 +08:00 | 记录全量第 21 至 23 轮端口匹配与驱动枚举结果

三轮保持同一完整固件、RTX 3050、离线和 240 秒限制。Mach 连接匹配检查分别为 362/362、351/351、333/333。第 23 轮 driverkitd 开始访问真实扩展并打开 AppleCentauriAlpha.dext/Info.plist，架构报错和 SIGTRAP 消失，但五个实例均 SIGKILL 后重启。另有 terminusd 三次 SIGTRAP，nehelper 返回前策略会话创建未实现。最新全量 106/724 个服务镜像已验证，未出首帧。三组 Python 测试共 85 项通过，原有 powerd 基线保持不变。

## 2026-12-27 21:14:46 +08:00 | 实现离线系统服务的 NECP 策略会话生命周期

第 23 轮 nehelper 六次 necp_session_open(0) 均未实现。仅为经固件信任缓存和签名布尔权限核验的系统进程开放客体策略描述符，优先级和进程锁跟随共享文件描述，绑定 PID 与审计版本。控制接口与客户端分开，未支持的策略安装仍返回错误，不改变宿主路由和离线套接字限制。Windows native_memory 验证无权限拒绝、参数校验、复制与关闭、离线约束，测试通过。尚需验证真实进程间传递。

## 2026-12-27 21:22:34 +08:00 | 按启动参数分别处理活跃和非活跃的 Jetsam 终止标志

核实第 23 轮 4 个 driverkitd 工作进程读取 AppleBCMWLAN 时超出私有内存限额，最后 1 个只有等待记录。原实现把每个阈值视为硬限制。依照 XNU spawn_internal.h 0x04 和 0x08 两个独立标记保留等额阈值的执行差异，非致命超限继续计费并记录，硬限制和宿主上限仍生效。新增原生用例覆盖等额软硬组合、活动状态切换、分页和普通映射，native_memory 通过。

## 2026-12-27 21:23:29 +08:00 | 按 24C69 目录补齐公开和私有框架的包信息与签名资源

apsd 使用 CUTWeakLinkSymbol 查找 PushKit 的 PKNonMacTokenName 时返回空指针。缓存有镜像，但第 23 轮缺少框架目录。完整安装按 OS 顶层框架目录枚举，限制路径和重名，依原路径补齐 Info.plist 和 CodeResources，不影响单服务安装。13 项固件测试通过。实提后配套文件从 4863 增至 10767，共检查 10857 项，缺少 90 项；1940 条登记对应 1926 个可执行路径，仍有 8 条路径在固件中找不到，按设计返回非零。

## 2026-12-27 21:32:38 +08:00 | 记录第 24 与 25 轮回归并校正驱动退出统计

交叉核对第 23 轮工作进程和启动器记录，纠正 5 个实例全退出为 4 次内存超限、最后 1 个等待 IPC。更新复现命令、框架配套文件计数和两轮固定哈希。第 25 轮 driverkitd 记录 0x8008 和一次 6 MiB 软阈值告警，apsd 找到 PushKit 包；两者各加载一次，无先前重复异常。全量仍无首帧，NECP 会话已创建，尚未传递。

## 2026-12-27 21:34:03 +08:00 | 通过专用 Mach 文件端口传递受限的客体 NECP 策略会话

第 24 轮证实原始服务卡在 fileport_makeport。为有权限的客体策略会话实现文件端口导出与导入，复用 WSM 活跃共享映射与发送权生命周期，拒绝 guest VM 直接映射、非策略对象及跨进程二次转发。共享进程锁按 PID 和审计版本检查，原始网络隔离不变。新桥采用独立 --policy-fileports 哈希配置，旧桥与原回归基线不变。验证 37+36 项 Rust、87 项 Python、native_memory、trust_ports 默认及 service-bootstrap、boot-statuses、hybrid-notify 通过，跨任务验证共享写入和释放。旧桥 service-bootstrap 亦通过。

## 2026-12-27 21:41:20 +08:00 | 记录第 26 轮真实策略会话传递及全局崩溃统计

更新完整候选启动命令和共享策略会话的边界。第 26 轮 nehelper 六次导出，三个 terminusd 实例各自导入并成功设置优先级和进程锁，策略添加动作 1 返回 ENOTSUP。第 23 至 26 轮按服务和 PID 去重，每轮 logd 14 次、liveactivitiesd 5 次、terminusd 3 次 SIGTRAP。第 26 轮无 SIGKILL。106/724 个服务验证镜像，350/350 次端口匹配，240 秒内未达到首帧要求。

## 2026-12-27 21:44:14 +08:00 | 为离线 NECP 会话实现策略增删查询与批量应用

依据 XNU 的紧凑 TLV 和第 26 轮 terminusd 请求，动作 1–6 在 16 KiB 共享页中维护待应用和已应用的策略表，每表最多 64 条、7552 字节。只校验外层结构并保存条件与结果原文，不解释流量、不改宿主路由。先写回 ID 再发布记录，测试覆盖截断、写回失败、文件端口重开后的读取删除与快照隔离。Windows native_memory 与 87 项 Python 回归通过，第 27 轮 host SHA256 AE74461FCE79076198C69C93E2E3D51F756AE88DC21E1C0A1B63221DCBA0A002。

## 2026-12-27 21:48:17 +08:00 | 采集 launchd 报告的全局异常退出并按服务与 PID 去重

在筛选已跟踪的服务之前记录 launchdSignalExits，保留首条行号、PID、标签和信号。对重复代理通知去重，单列 SIGKILL，不改变已验证服务的崩溃判定。新增未跟踪标签和重复事件回归，三组 Python 测试共 88 项通过。第 27 轮启动时已加载此前的采集器。

## 2026-12-27 21:57:22 +08:00 | 补齐系统数据卷 fchownat，保留目录模式与客体身份检查

第 26 轮日志显示 root logd_helper 设置 diagnostics 为 0751 后，使用 AT_SYMLINK_NOFOLLOW 移交给 272:272 时收到 ENOSYS。通过现有元数据句柄与所有权表支持绝对和目录相对路径，不改 Windows ACL。新增移交、保留模式、只读拒绝及错误标志测试。原系统数据测试仍假定 fchmodat 改成 0600 不支持，改为 fstat 分别读回 0644、0600 并验证无效请求不会改动。第 28 轮宿主及新编译的 ARM64 客体通过 test_boot_identity 和 test_boot_system_data。

## 2026-12-27 22:04:04 +08:00 | 记录第 27 至 28 轮策略应用和日志目录移交验证

第 27 轮 libxpc 提前异常，隔离复跑 27b 与 28 均确认 terminusd 三条策略添加并提交成功。第 28 轮 logd_helper 五次 fchownat 成功，logd 可收消息，全局仅见 liveactivitiesd 六次 SIGTRAP。108/724 个服务镜像验证、369/369 端口匹配。RTX 3050 被选中，SpringBoard 查询 RunningBoard 仍等待，指令预算耗尽未见首帧。保留原基线及验收条件，更新复跑命令与策略存储说明。

## 2026-12-27 22:07:04 +08:00 | 为 AppleKeyStore 接入 IOKit 通用事件订阅

第 28 轮 liveactivitiesd 在 SessionSyncEngine+0x21728 中断，24C69 缓存中的调用链显示 MKBEventsRegister 查询 AppleKeyStore 后向其注册 IOGeneralInterest。将该设备接入 MIG 2869 复杂消息和既有订阅对象，保留唤醒权直至释放，未生成虚假的状态变更。新增真实匹配、四项引用、释放、截断与电源专用事件拒绝测试。trust_ports 默认、service-bootstrap、boot-statuses、hybrid-notify 均通过。第 29 轮宿主 SHA256 9812CB1F0973D4CE72515002F104E317BB3303027EF1EEDD059E1839A1444289。

## 2026-12-27 22:14:34 +08:00 | 队列腾出空间后向等待中的客体发送一次 Mach 可写通知

重新关联第 28 轮 SpringBoard 的回复端口 2f03，确认 launchd 已回复查询。连接握手两次超时，第二次带 MACH_SEND_NOTIFY，之前延迟订阅未被激活。区分订阅和启用状态，通过 WSM boot_poll 字段 3 只查询发送权是否可写，恢复时发送消息 66。保留死名称通知并用 --send-possible 单独固定桥组合。新增单槽队列测试，确认普通超时不触发、通知重试在腾出空间后仅触发一次。73 项 Rust 库测试、四组 trust_ports 和 89 项 Python 回归通过。

## 2026-12-27 22:27:56 +08:00 | 记录第 29 和 30 轮真实订阅、握手恢复与内存保护结果

修正第 28 轮的等待阶段归因。第 29 轮 liveactivitiesd 成功订阅并保持运行。第 30 轮触发内存保护，30b 对本轮低 CPU 进程请求 80 次工作集回收后耗尽指令预算。RunningBoard 收到六条 SpringBoard 消息，119/724 个服务镜像获验证，582/582 端口匹配，但仍无首帧，出现 29 次 SIGTRAP 和 1 次 SIGKILL。

## 2026-12-27 22:30:31 +08:00 | 直接从 24C69 框架清单补齐 Core Data 模型和迁移资源

第 30b 轮 passd 三次在 FinanceKit 初始化数据模型时中断。新增 -framework-models 读取 APFS 公共和私有框架顶层编译模型、迁移映射及模型目录中的版本文件，排除链接和不安全路径。替换手列的三个模型目录。Go 两套测试、90 项 Python 测试通过。首次提取网络超时，重试后 178+1014 个模型资源无缺失，支持文件净增 1135 至 11902/11992。核查 1940 条注册、1926 个可执行路径，仍有 8 个路径不在三个固件卷中，保留缺失报告。

## 2026-12-27 22:37:58 +08:00 | 记录第 31 轮 FinanceKit 模型读取和服务回归

补齐完整固件清单和候选根哈希。passd 读取 Finance.momd/VersionInfo.plist 及 24B-474.omo 后持续运行，未再出现 FinanceKit 致命错误。120/724 服务镜像经验证，382/382 端口匹配，atc 三次和 biomed 两次 SIGTRAP。RunningBoard 收到握手但未确认直接回包，仍未出首帧。保持 powerd 电池基线。

## 2026-12-27 22:41:15 +08:00 | 区分模拟器执行超时、指令数耗尽和意外停止

第 28、29、30b、31 轮主进程尾部均为 guest exceeded execution budget，缺少指令耗尽时返回调度器的计数记录。旧代码在到达墙钟期限时使用了相同错误，不能凭旧分类判断指令耗尽。保持所有预算不变，新增忙循环分别触发 100 毫秒期限和 1000 条指令上限。新宿主通过三项合成启动测试和 90 项 Python 回归。

## 2026-12-27 22:43:43 +08:00 | 从 IPSW 递归提取同步、账户、用户事件和 SpringBoard 插件

第 31 轮 atc 栈指向未发现同步客户端的断言。加入受目录白名单限制的 APFS 文件清单，排除链接、越界、重名和循环，沿用现有提取流程。9 个目录共 1025 份文件纳入支持清单，新增 1012 份，合计 12927/13017。确认 11 个同步包与 4 个 SpringBoard 插件的可执行文件存在，34 个用户事件插件中 AppleHDQGasGauge 在 OS 目录仅有元数据和签名，不能据此宣称可运行。Go 测试与 91 项 Python 测试通过，仍有 8 个注册程序路径缺失。

## 2026-12-27 22:53:14 +08:00 | 让高并发启动的空闲后台进程在内存紧张时回收自身驻留页

第 32、32b 轮均因物理可用内存低于 3 GB 保护线而停止。超过 64 进程配置时，仅在非前台客体工作进程进入等待后，以 2 秒间隔采样自身 CPU；低于 200 毫秒 CPU、驻留超过 80 MiB 且可用物理内存不足总量三分之一和 11 GiB 时，最多每 30 秒向 Windows 请求一次自身工作集回收。不改映射、账本、作业上限或启动策略。补充限定为单行的 Objective-C 异常原因诊断，定位 biomed 中止。native_memory 验证压力门槛、采样、限频及日志边界，通过。

## 2026-12-27 23:06:39 +08:00 | 支持系统服务通过 XPC 传递只读数据目录

针对第 33 轮 biomed 在 xpc_fd_create 触发的异常，为已验证平台程序加入独立的目录文件端口。通过不可映射的快照传递客体路径、卷、文件标识和创建时间，接收进程重新检查权限与身份。拒绝受保护描述符、普通文件和替换后的目录，不传递宿主句柄，不共享目录游标，保留 NECP 权限检查。Windows native_memory 及 trust_ports 默认、service-bootstrap、boot-statuses、hybrid-notify 均通过，包括目录拒绝、相对打开、跨端口移动与释放。

## 2026-12-27 23:15:03 +08:00 | 记录第 32 至 34 轮完整服务启动结果和目录端口边界

修正旧宿主无法区分指令上限和墙钟期限的结论，更新 9 组插件资源及重放命令。第 34 轮同一固件根下验证 133/724 个守护程序镜像、407/407 端口匹配，已出现成功的目录导出，但 biomed 三次 ENOTSUP 后中止，另有一次 SIGKILL，appplaceholdersyncd 两次中止。无首帧，电池智能和电源体验服务无启动尝试，AKS 未就绪，保留原回归基线。

## 2026-12-27 23:16:07 +08:00 | 定位 biomed 匿名临时文件和占位应用同步中断

核对第 34 轮 PID 41、139、188，均为以 0600 创建并立即 unlink 的读写临时文件，fstat 仍成功，导出返回 ENOTSUP。不能通过重新打开路径恢复该类描述符，后续需保持打开文件及其寿命。全局 17 次文件端口导入有 15 次成功，两次失败均传入空端口。另两次应用占位同步中断位于相同偏移，尚未证明其触发原因。仅更新证据，git diff --check 通过。

## 2026-12-27 23:21:44 +08:00 | 通过启动会话传递已 unlink 的读写临时文件

解决第 34 轮 biomed 创建匿名文件后无法通过 XPC 转交的问题。在恢复受管理的子进程前，监督进程按启动 PID 和审计代次一次性绑定仅含 PROCESS_DUP_HANDLE 权限的工作进程引用。使用现有 WSM 文件端口维持队列引用和共享偏移，不重开旧路径。仅接受已验证平台进程在系统数据卷上无保护、已解除链接的普通读写文件，排除追加和非阻塞方式。新增 --temp-fileports 独立校验桥接库哈希。37 项 IPC、36 项桥接、91 项 Python、native_memory 和 trust_ports 四组测试通过，包括错误代次、重复绑定、排队期间原句柄关闭、共享游标与最终回收。

## 2026-12-27 23:30:53 +08:00 | 从 24C69 扩展提取后台服务配置和同步客户端描述

按 D27AP OS 卷实际清单新增 24 组服务资源，包含 replicatord 8 份客户端配置、PerfPowerTelemetry 34 份元数据、RunningBoard、BackBoard、LifecyclePolicy、Trial、FeatureFlags 等。受限目录共 3317 个文件，支持文件增加 2223 份，达到 15150/15240，复核 1940 项注册和 1926 个程序路径，仍缺 8 个，保留非零退出。AppPlaceholders 下存在 Windows 不支持的星号文件名，未放宽路径校验。92 项 Python 测试通过。第 35 轮已验证临时文件的导出和导入，无 objc-fatal，biomed 随后在 setFileLimitWithError: 的失败分支中断；占位服务在收到容器回复后仍报未提供沙盒令牌，新增描述文件不代表已经解决。

## 2026-12-27 23:33:18 +08:00 | 实现可继承的 Darwin 文件描述符软硬限额

第 35 轮 biomed 两次在 setrlimit(0x1008) 返回 ENOSYS 后进入 setFileLimitWithError: 失败分支并读未映射内存。为 RLIMIT_NOFILE 实现查询和设置、启动与 exec 继承、硬限额权限校验和分配限制。沿用 256 默认软限额，选用 10240 作为模拟器硬上限，按最小空闲编号判定容量，保留调低前已打开的高编号文件。其他资源的设置仍不支持。native_memory 测试通过，覆盖参数、权限、软限额、调低后重用和高位 dup2，宿主编译成功。

## 2026-12-27 23:41:15 +08:00 | 记录第 35 和 36 轮服务启动、文件端口与限额验证

记录重放参数、宿主和固件哈希及私有通道的权限边界。第 36 轮 limits 合成客体及三项 cache 启动测试通过；biomed 两次设置上限成功，后续暴露仍有名称的只读 lock 文件导出缺口。configd 读取 11 组插件元数据后有两次未映射内存读取，尚不能判定由哪个插件引起。全量仍未出首帧，保留通过的 powerd 基线。

## 2026-12-27 23:43:57 +08:00 | 保留系统数据只读文件端口的访问权和打开状态

第 36 轮 biomed 在导出以 0x21000200 打开的流 lock 文件时遇到 ENOTSUP。WSM 保存该只读打开文件和客体名称，接收方保留原始句柄权限和偏移，不通过路径重新打开。排除带保护、仅元数据、追加和非阻塞描述符。--data-fileports 固定新桥哈希，旧桥参数继续可用。37+36 项 Rust、92 项 Python、原生文件测试及 trust_ports 四组均通过，专门验证错误卷路径、写入拒绝、临时文件和只读文件端口类型隔离及释放。

## 2026-12-27 23:52:47 +08:00 | 为离线系统服务提供本地 Darwin 内核事件订阅

第 36 轮 configd 两次调用 AF_SYSTEM/SOCK_RAW/SYSPROTO_EVENT 失败，KernelEventMonitor 的 prime 随后把空队列传给 dispatch。为 System Mode 增加独立的只收事件队列，支持按 vendor/class/subclass 过滤、FIONBIO、接收缓冲区和可读等待，不打开 Winsock，不改变网络策略。离线接口目前静态，不注入虚构变更。native_memory 使用合成消息验证过滤、截断、窥读及取出，并验证离线系统调用读空队列 EAGAIN、禁止写入、其他网络套接字仍被拒绝。

## 2026-12-27 23:58:54 +08:00 | 记录第 37 和 38 轮 biomed 与 configd 存活验证

第 37 轮只读文件端口使 biomed 运行至超时，flock 仍未实现。第 38 轮 configd 取得事件描述符 3，设置过滤器、非阻塞和接收缓冲区全部成功。两服务均持续运行，未见未映射读取或 Objective-C 致命错误，仍有 appplaceholdersyncd 两次 SIGTRAP。验证 130/724 个守护程序镜像与 474/474 条端口匹配，不等同于服务就绪。无首帧，继续沿用原基线。

## 2026-12-28 00:13:42 +08:00 | 空闲系统服务利用 Mach 唤醒事件减少重复队列查询

第 38 轮 SpringBoard 发给用户 cfprefsd 的七条请求均到达，截止只看到六次回包。超过 64 进程的启动中，非前台直接子进程在连续空闲、支持批量查询和事件唤醒时，逐步将远端查询从 3ms 延至 24ms。等待时事件直接唤醒，运行中每 3ms 检查事件，发送压力、待收消息和死亡事件恢复短间隔。保留超时回退，未调整预算、注册或服务启动策略。native_memory 验证间隔与事件，trust_ports 默认及三个分组均通过。

## 2026-12-28 00:20:11 +08:00 | Allow expanded service boots to budget up to 160 processes

第39轮在127个子进程时记录33次表满，135/724通过映像验证，491次端口匹配，仍超时无帧。扩大宿主共享进程表，扩展模式可单独指定128到160，保留原默认值和固定基线，未修改任务策略。93项 Python 测试和含表满、回收复用用例的 codesign 原生测试通过。

## 2026-12-28 00:21:32 +08:00 | Extract power and Trial defaults from the matching IPSW

按 powerd 实际读取路径，从 D27AP OS 卷提取 20 个电源相关框架和两组 Trial 静态资源。支持文件由 15150 增至 15680/15770，预测参数文件 12952 字节，不构造运行时 provider 清单。16 项提取测试通过，检查 1940 个注册项，1926 条可执行路径中仍有 8 条固件缺失，提取器按预期返回 1。

## 2026-12-28 00:30:42 +08:00 | Pack Darwin file sizes and allocation fields for SpringBoard cache scans

按第39轮 SpringBoard 缓存目录枚举实参 82079e0b/0/0/22d/0、FSOPT_PACK_INVAL，补齐文件数据长度、分配空间、设备及块大小，目录保留无效槽，位图仅标可用字段。合成 ARM64 测试在第40轮宿主复现 ENOTSUP 退出141，第41轮宿主通过 test_boot_system_data 和 test_boot_identity。

## 2026-12-28 00:39:46 +08:00 | Correct supervisor saturation counts and record full boots 39 to 41

更正先前只查 worker 导致的漏报。按 startup.stderr.log 复核第33至39轮表满分别为0、12、9、15、14、18、33次。第40轮外层命令超时，第41轮正式预算超时，均未达到144上限，不能判定扩容收益。第41轮两次壁纸缓存枚举成功，验证92个映像，200次端口匹配，未见 powerd 读取新增参数，无首帧。继续保留 0bae8b4 为回归基线。

## 2026-12-28 00:44:18 +08:00 | Implement Darwin flock for shared guest file descriptions

第39轮 biomed 等三个进程的27次 flock 返回 ENOSYS。复用跨进程区间锁表，以打开的文件描述为所有者，支持只读句柄独占、共享、非阻塞竞争、取消、dup 后最后关闭释放，保留 fcntl 的访问模式校验。原生跨进程测试通过。新 ARM64 客体在41宿主退出143，在42宿主通过 system_data 和 identity 两项测试。

## 2026-12-28 00:45:51 +08:00 | Install D27AP CoreServices bundles and LaunchServices data from IPSW

列出 OS 卷 CoreServices 全部1031个文件并补入缺失的804个，含 powerd 的断言配置、Trial、LaunchServices 初始数据库和 ReportCrashService。扣除已登记启动目标后，支持文件覆盖16601/16691，仍有8条可执行路径在固件中缺失。93项 Python 测试通过。未构造固件中不存在的 SystemVersion.bundle 或 FeatureFlags 覆盖项。

## 2026-12-28 01:00:53 +08:00 | Honor process umask on boot data creation and preserve it through spawn and exec

第42轮321次 umask 均为 ENOSYS。改为记录每进程低九位并返回前值，普通、相对、受保护和 guarded 创建以及目录创建使用掩码，已存在文件不重置，显式0000与未设置区分。spawn 复制并经 exec 保留。合成 ARM64 客体在42宿主退出144，43宿主通过 system_data、identity、registered_memory、spawns_and_waits_for_child、nested_spawn 和 Windows 原生内存测试。

## 2026-12-28 01:14:15 +08:00 | Decode Darwin extended permission requests before changing boot metadata

对比42和43轮，容器根权限0755后设置 ACL 的 chmod_extended 调用未实现，部分子目录创建被拒。按本地 Darwin kauth.h 解析有界 filesec，支持不更改属主且无 ACL 的模式变更。拒绝畸形头及暂未支持的 ACL，不进行部分更新。回归测试在43宿主退出148，在44宿主 system_data 和 identity 均通过。

## 2026-12-28 01:24:42 +08:00 | Apply container group ACLs to boot volume creation and inheritance

第44轮19个容器提交 group UUID 末尾012b，固件 DarwinDirectory 对应 systemusers GID299。仅支持 root 设置单组许可 ACL，分离目录直接权限和子项继承，检查实际组成员，区分创建文件、创建目录、删除、覆盖并实现扩展 stat 往返。未支持的 ACL 格式继续报错。原生测试覆盖非成员拒绝、继承及删除限制，ARM64 测试在44宿主退出150，45宿主通过 system_data 和 identity。

## 2026-12-28 01:28:51 +08:00 | Report SpringBoard progress and audited Mach waits after expanded boots

扩展模式验收后生成 springboard-progress.json 和 ipc-waits.json，独立记录 AKS 严格查询、基线首个查询差异、局部端口与 audit PID、候选通信链和通知。缺证据与查询失败分离，不改变计时和验收。离线对照06及43，前四个事件一致，43未观察到下一条 chronoservices；等待链候选为27→103→1，不能仅据截点认定死锁。两组报告及启动回归共28项测试通过。

## 2026-12-28 01:31:50 +08:00 | Check mobile preference creation against the parent of a live reservation

第18到19轮写入检查从45次允许变为352次拒绝。已验证身份的 cfprefsd 对移动客户端的直接偏好文件执行写入探测时，核实本进程仍持有由实际创建返回的新建 O_RDONLY 占位描述，校验同名、全文件ID和创建时间、普通空文件、单链接、root:root 0600及父目录写和搜索权限。保留既有文件与读取判定，不改全局属主。Windows 原生与 codesign 测试通过，覆盖关闭后再打开、改名、父目录只读或不可搜索。

## 2026-12-28 01:39:42 +08:00 | Index live Mach no-senders notifications by kernel port object

将每次发送后的全端口扫描改为遍历已注册 NO_SENDERS 的对象，保留对象顺序、阈值、发送权及在途检查、备份接管和销毁语义。新桥接库用独立哈希选项验证，旧基线不变。Rust IPC 40项和桥接36项通过，四种 trust_ports 模式及29项 Python 测试通过。性能效果需整机复测。

## 2026-12-28 01:45:41 +08:00 | Separate reference-inferred IPC peers from observed boot waits

第46轮未见暂存的显示消息无法单凭本轮定位。可选参考证据仅对相同映像、ID、长度及唯一且全部完成的审计回包进行角色映射，排除通用 XPC 消息。自动报告分开列出本轮与参考推断链，参考不完整仍保留本轮信息。33项测试通过。第46轮显示链候选为 SpringBoard→backboardd→launchd，不能由此断言死锁。

## 2026-12-28 01:48:19 +08:00 | Retain active display service working sets until memory pressure rises

第46和47轮 backboardd 各发生3次工作集回收，runningboardd 各2次。对已有身份校验确认的显示和前台协调服务沿用普通轮询，物理余量低于4GiB仍按空闲和驻留大小回收。其余后台进程维持原策略，未提高 Windows 优先级。Windows 原生测试通过，包含阈值和小工作集测试。

## 2026-12-28 01:55:08 +08:00 | Record full service boots 42 through 48 and the remaining display waits

记录新固件根 fc031d1b、42至48轮映像、进程表、权限和偏好修复结果及自动报告读法。第46轮验证142个映像，18次 SpringBoard 偏好写入检查允许，PrototypeTools 文件保存146字节。第48轮验证138个映像，显示相关回收由5次减至3次，仍无帧。544字节请求未见接收，runningboardd 到 PerfPowerServices 和 launchd 的候选链未证实因果关系。最终114项 Python 测试通过。

## 2026-12-28 01:59:47 +08:00 | 为超时返回的空闲后台 Mach 轮询留出调度间隔

大规模启动时同步管道调用可能耗尽下一轮的等待。仅对有事件支持且已过期的空闲批量快照，按返回时刻再等 3ms，保留事件抢占、继承通知的检查期限、非空队列和按需接收。每 512 次记录总耗时、空闲过期数及事件唤醒数，供第 49 轮对照。增加快慢快照及事件测试，Windows native_memory 和 trust_ports 四模式均通过。

## 2026-12-28 02:01:03 +08:00 | 按启动时钟汇总 launchd 收件和后台 Mach 轮询

基于相邻客体时钟探针按起点分 20 秒窗口，含创建进程的区间仅计一次上界，按 PID 和映像版本匹配 SpringBoard 暂存消息。每个后台进程只保留末次完整累计样本，缺失不作零值。扩展服务验收完成后写 boot-timing.json，保留尾部未计时事件，不改变验收。2 项时序和 8 项 SpringBoard 相关测试通过。

## 2026-12-28 02:06:59 +08:00 | 缩短 WSM 发送权扫描与同名 MAKE_SEND 的临界区

第 49 轮 139 个映像通过，SpringBoard 停在第 8 个语义事件，240 秒无画面。136 个工作进程报告累计 2752512 次后台快照，只有 6051 次空闲过期。共用任务发送权检查，在候选集清空时结束，保留通知对在途消息的独立检查，快照锁外分配和回填。文件端口回收也在无候选时返回。同名 MAKE_SEND 校验保留名后原位累加引用，避免克隆命名空间。新桥由 --short-scans 单独固定，旧基线不变。41 项 IPC、36 项桥、14 项启动回归和四模式 trust_ports 均通过。

## 2026-12-28 02:13:59 +08:00 | 允许稳定队列和未订阅的回复权进入后台轮询退避

第 50 轮通过 141 项映像，SpringBoard 8 个事件，powerd 和 audiomxd 已验证，另两项无启动尝试，仍未出帧。后台累计 2732544 个样本，事件唤醒仅 9850 次。只将队列深度变化及受监控的回复权视为活跃，保留发送就绪和有等待发送者的快速检查。深度稳定时仍可直接取队首。扩充累计快照统计并兼容原报告。在真实 WSM 队列上验证八轮检查后立即取件，四模式 trust_ports 及 117 项 Python 测试均通过。

## 2026-12-28 02:20:03 +08:00 | 接收权交接时唤醒已有积压的队列并核对 WSM 路由

第 51 轮触发提交余量保护，已按独立宿主路径清理残留，未产生完整验收。截断日志中 1234944 个样本有 690817 次深度稳定，SpringBoard 的 5b9175 仍无可证回复。修复 MOVE_RECEIVE 途中消息到达时新持有者缺少唤醒的问题。--handoff-wake 固定新桥并按指定消息号和常见 MIG 回复号记录内核事件，仅记录宿主序号、审计 PID/版本和在途状态，锁外输出。IPC 报告用消息序号合并乱序阶段，不把回复号推断为已配对。41 项 IPC、36 项桥、15 项启动、13 项离线 IPC 与四模式 trust_ports 均通过。

## 2026-12-28 02:27:23 +08:00 | 限制扩展启动后台服务的 Unicorn 代码缓存

第 52 轮改用 128 进程诊断，phase5a 记录 140 个已验证映像、预算超时且无帧，报告采集受提交保护中断。首次证实两轮 SpringBoard 请求 5b9175 和 backboardd 回复 5b91d9 均出队；powerexperienced 已验证，batteryintelligenced 仍无尝试。针对内存压力，在 CPU 初始化前给扩展启动中 launchd 直属后台服务设置 32 MiB 翻译缓存，保留按需提交，前台应用、显示服务、launchd 和 64 进程基线不变。x64 优化构建通过，原有四个编译警告仍在。

## 2026-12-28 02:35:23 +08:00 | 在启动报告中区分子进程表满与服务创建失败

第 53 轮 128 进程配置正常收集，139 项映像通过，SpringBoard 达 41 个事件且 AKS 成功；dmd 多次创建失败 35，日志同时存在 127/127。按时钟窗口计数进程表耗尽，独立从 phase5a.json 汇总服务最近的创建资源错误和映像状态，避免将每个错误都归为进程表满。报告缺失返回未知。3 项时序测试通过。

## 2026-12-28 02:40:45 +08:00 | 记录扩展启动的路由、容量与基线复核方法

整理 49 至 54 轮的桥版本、消息序号和资源保护情况，记录可重复执行的三个离线分析命令。明确第 53 轮 AKS 查询成功、dmd 创建失败和 dasd 仍未请求电池预测的区别。核对脚本参数名，保留独立电池基线。

## 2026-12-28 02:46:38 +08:00 | 记录 136 进程的全服务启动对照结果

第 55 轮在 136 进程上限下正常完成采集，148 个服务映像通过，三项必选已加载。SpringBoard 15 个事件，AKS 查询成功，dmd 仍有 5 条创建错误，未出帧。记录物理和提交余量，不以映像总数替代前台进度。120 项 Python 测试通过，基线保持不变。

## 2026-12-28 02:49:41 +08:00 | 为 WSM 消息缓冲区省去未使用的 Dynarmic 直访页表

每个工作进程的 IPC 暂存空间通过受检页面读写，无需承载 CPU。新增独立构造路径，避免为暂存区保留和提交 16 MiB 直访表，普通 CPU 构造路径不变。启动器用 --compact-staging 单独固定新桥且沿用路由诊断。验证空指针暂存区实际读写、CPU 直访表存在、保护及队列转交。41 项 IPC、37 项桥接、16 项启动回归、四模式 trust_ports 通过。实际物理占用另测。

## 2026-12-28 02:52:09 +08:00 | 为扩展服务共享无需重定位的只读 dyld 文件页

固件映射表中最大和当前权限均为 R 或 RX、且不带 slide 表的区域可直接以只读文件视图提供。在 Unicorn 物理缓存高端按段懒映射，低端保留完整私有预算，仍逐页登记、检查客体权限与计费。禁用对共享槽的宿主写入，映射失败继续使用原读取路径。重定位、可写常量、动态数据与 64 进程基线不变。新增合成映射的正反例，native_memory 通过，x64 优化构建通过。

## 2026-12-28 03:00:53 +08:00 | 在 Unicorn 系统服务加载完成后释放独占映像缓冲区

扩展启动的系统工作进程将可释放的输入向量交给后端，Unicorn 仅在映像各段复制和启动哈希计算完成且向量与输入完全一致后释放容量。exec 每次独立准备替换映像。其他后端、普通应用和基线保留原借用方式。x64 宿主构建及 ARM64 native、x64 WSM probe 对象编译通过。使用 ld64.py 指定的无 libSystem 夹具后两版宿主均通过 16 项 Cache 测试。第 56 轮 136 进程实测物理与提交最低余量 4962/14650 MiB，148 项映像通过，AKS 成功，dmd 未启动。

## 2026-12-28 03:14:45 +08:00 | 扩展启动时为已验证的显示服务线程分配交互调度优先级

第 57 轮 144 进程确认 dmd 启动且收到连接；第 58 轮 160 进程验证 157 个映像，未观测到进程表满，SpringBoard 显示请求仍只入队，backboardd 的主线程等待回复。只对沿用既有身份判断的三类显示服务，在正常进程和线程优先级下将 Unicorn 执行线程提升一级，作用域退出时恢复。保持任务策略、后台优先级、进程类与基线不变。native_memory 检查非目标、作用域内与退出后优先级，x64 优化构建通过。

## 2026-12-28 03:23:10 +08:00 | 记录共享缓存与 160 进程全服务回归证据

汇总第 55 至 59 轮的进程上限、最低可用物理内存与提交余量、映像验证数量和 SpringBoard 进度。第 59 轮显示线程优先级在 PID 22、27、58 生效，未证实首帧加速。仍无 batteryintelligenced 启动尝试，未更改回归基线。121 项 Python 回归、16 项缓存短测、原生内存与四模式端口测试、41 项 Rust IPC 和 37 项桥接测试通过。

## 2026-12-28 03:26:15 +08:00 | 按一次性回复权关联 WSM 请求与实际回包

扩展服务使用 --rpc-routes 固定新桥，记录 XPC 与显示相关入队、出队、丢弃和直接回复序号。仅给已跟踪的头部一次性回复权附加宿主序号，不向客体传递。按消息序号合并乱序回包，标注缺失证据和转发限制。验证同一接收端上两份独立授权和逆序日志。42 项 IPC、37 项桥、17 项启动、14 项报告及四模式 trust_ports 通过。

## 2026-12-28 03:35:04 +08:00 | 满队列恢复可写时唤醒发送方并分离启动路由日志

第60轮在240秒超时，SpringBoard停在第8个事件，显示请求19511入队未取。路由打断启动行造成105个映像的低估，离线仅移除完整插入行并按原规则重放得到156个。第61轮将路由独立写入并保留旧证据读取。WSM在快照锁内有界登记唤醒，取出、调大容量或销毁时复核发送权，任务退出清理。只有确认登记才允许空闲退避，旧桥和失败路径保持快速查询。固定候选哈希，不变更powerd基线。Rust 42+37、Python 124、原生内存与四种端口测试通过，完整启动另验。

## 2026-12-28 03:36:04 +08:00 | 按审计版本汇总系统服务的往返和未完成序号

第60轮backboardd发往两条cfprefsd路径的请求分别有17/17、17/18次完成。新增rpcPeers，以取件方为准，将仅入队和移交中的端口分开；身份版本变化时不沿用新映像，未关联的显示回复也不算新请求。保留原始路由和等待证据。15项IPC报告回归通过。

## 2026-12-28 03:42:03 +08:00 | 扩展服务启动时保持已验证的 launchd 工作线程响应

第61轮使用160槽、未禁用任务。对比第60轮，累计轮询样本1797632降至927744，最长退避占比32.73%升至67.08%，84个进程确认登记237490次。cfprefsd到launchd的取件等待按相邻时钟估算从70.89秒降至12.34秒。SpringBoard恢复41事件、AKS成功，172个映像通过，DMD成功，batteryintelligenced未启动，表满两次，240秒仍无帧。第62轮把临时线程优先级提升扩展到经验证的/sbin/launchd，仅在超过64槽时使用，保留Windows默认优先级检查和退出恢复，不改变任务策略。x64构建和native_memory恢复测试通过。

## 2026-12-28 03:49:27 +08:00 | 追踪移交中接收权的外层队列持有者

第62轮确认launchd线程提升，170个映像通过、41个SpringBoard事件、AKS成功、表满5次，未触发电池智能服务或首帧。PerfPowerServices与dasd等存在移交中请求。选择transfer-routes的候选桥在快照锁内沿接收权转移链查询外层持有者，按版本记录跳数和身份，与实际取件方分开；扩展追踪launchd的400002c8消息。旧版路由和固定哈希保留。Rust 42+37、Python 126和四组端口测试通过。

## 2026-12-28 03:53:35 +08:00 | 补充进程磁盘限速和系统服务本地流式套接字对

第61和62轮共7次内存维护启动在IOPOL_THROTTLE断言失败，mDNSResponder.reloaded反复因socketpair返回ENOSYS退出。按XNU kern_resource.c 的进程默认值实现磁盘策略0、1、3，保留两种exec路径，在同步文件读写期间使用Windows线程后台模式并恢复，无法进入时让出调度；不改低空间写授权。系统模式允许纯内存AF_UNIX流式对和FIONBIO，保持对外socket关闭。native_memory及Cache与两种exec路径共17项短测通过，测试dyld须使用-no_fixup_chains独立链接。第63轮再核验服务。

## 2026-12-28 03:54:23 +08:00 | 按进程汇总系统工作进程退出诊断

第61、62轮有多个服务重复因同一错误退出。复用现有IPC证据扫描，按PID和执行代次记录最后一条宿主诊断与最近的ENOSYS或ENOTSUP调用行，避免跨exec错误归因。仅记录分类和位置，不将附近错误认定为退出原因，保留独立验收。16项离线测试通过。

## 2026-12-28 04:02:10 +08:00 | 从 D27AP 固件补齐音频驱动及 MediaExperience 策略

第63轮mmaintenanced与mDNSResponder各一个映像核验通过且未见此前断言和提前退出。170个映像通过，41个SpringBoard事件，未出帧。音频服务仍有两次异常退出。按原版24C69目录补入Audio/Plug-Ins及MediaExperience顶层策略和D27子目录，不引入其他机型的音量表。独立D盘候选复制20862文件，另从同版IPSW提取79份音频文件，75份新增，全部逐个SHA-256一致。固件路径17项测试通过。

## 2026-12-28 04:03:08 +08:00 | 补充线程异常端口查询与本地流套接字无地址收发

searchd反复查询3614得到MIG_BAD_ID后触发断言。新增存活线程检查、请求形状与掩码校验，共用现有空异常端口列表编码；宿主尚不能安装或派发线程异常，不对set或swap报告成功。mDNSResponder多次无地址sendto返回ENOSYS，允许系统进程已连接的纯内存流式对使用无地址sendto和recvfrom，带地址发送与外部网络继续被拒。新旧路径覆盖17项ARM64短测和四组端口回归。

## 2026-12-28 04:03:55 +08:00 | 从同版 launchd 注册表解析 Mach 服务提供者

名称前缀可能与实际服务不同。第63轮中com.apple.coreduetd.context由contextstored提供，后者等待calaccessd。扩展报告按PID及版本汇总查询首末行与次数，按完整MachServices键回查所有声明标签及尝试PID，注册与实际取件进程分开。缺失清单时保留其他证据，不改变启动验收。17项IPC、8项SpringBoard、19项回归测试通过。

## 2026-12-28 04:12:12 +08:00 | 从原版固件补齐 locationd 的 LocationBundles 插件

第64轮171个映像、41个SpringBoard事件，无首帧。audiomxd单次启动未见崩溃，mDNSResponder本地sendto共70次全部成功；searchd已过3614，随后3613仍不支持。按实际MachServices核实contextstored等候calaccessd，后者主线程查询locationd.synchronous。原版OS卷49个位置插件覆盖日志中缺少的30个。复制第64轮候选根到独立第65轮目录，提取并逐个SHA-256核验新增253份文件，包括程序、清单、资源和签名。三个卷未见独立CoreGPS.framework，未生成替代文件。130项Python测试通过。

## 2026-12-28 04:19:23 +08:00 | 扩展候选启动容量并记录显示列表查询返回值

第65轮170个映像、41个SpringBoard事件，locationd访问49个插件目录。powerexperienced已查询thermalprediction并触发启动，但进程表159/159时未能分配电池服务PID。第64、65轮物理余量最低7037与6726MB，增加可选上限176，默认和基线不变。对简单36字节、NDR匹配的显示列表短回复记录返回码，报告按双方身份版本汇总，不把传输成功当作RPC成功。131项Python、四种端口、签名及工作进程容量测试通过。

## 2026-12-28 04:26:25 +08:00 | 让整页匿名可写内存条目跨 WSM 进程保持双向共享

第66轮176名额使powerexperienced触发的batteryintelligenced获PID268，四项服务映像均通过。audiomxd连续两轮0x400043映射成功后以MACH_SEND_INVALID_MEMORY拒发，随后launchd也出现导出错误；第66轮未出帧。将匿名非可清除整页、经掩码后仍为读写的条目接入WSM活动映射，复用必须整段连续，保留文件、清除控制、非整页及短切片限制。新增两子进程对64KiB映射首尾双向写入、释放后重新导出及旧视图一致性检查。native_memory和21项短测通过。

## 2026-12-28 04:30:06 +08:00 | 在端口销毁通知待取期间保留已有发送权的导出

第66轮 audiomxd 崩溃后，launchd 把服务端口 71103 放入本地备份通知，在通知取出前向 corespeechd 复制仍持有的发送权遭拒。仅允许已有发送引用且本地队列实际持有同名备份通知的 COPY_SEND 重新导出。新测试验证拒绝零引用、制造发送权及转移接收权，远端消息在通知取出后可读。四种端口测试通过。

## 2026-12-28 04:31:57 +08:00 | 按匿名映射来源区分实时共享与 spawn 注册内存

第 67 轮 launchd_cache_loader 的注册端口需要可继承 section。逐页记录 MAP_SHARED | MAP_ANON，只在整个范围均符合条件时对 masked RW 使用会话映射，保留 mach_vm_allocate 的 section 和原有保护检查。第 68 轮宿主编译成功，Windows 原生测试、131 项 Python 回归、22 项 ARM64 短测均通过，包括注册内存跨 exec 与音频映射重导出。

## 2026-12-28 04:38:46 +08:00 | 在受信任的 D27AP 启动中初始化系统钥匙串目录

第 59–65 轮 securityd 按 64:64、0700 首建，66 轮另一个客户端抢先创建导致服务无权创建数据库。固件未提供目录权限清单，因此按服务配置和实际 mkdir 行为，在启动并发客户端前用独立 VFS 上下文排他创建空目录。保留已有目录元数据与所有访问检查，不写入凭证。Windows 原生测试覆盖非特权拒绝、合法创建、重复初始化和权限保持，69 宿主编译通过。

## 2026-12-28 04:39:17 +08:00 | 记录第 60 至 68 轮全服务回归与 LaunchServices 等待链

记录进程上限、镜像核验、SpringBoard 执行阶段、复测参数与退出原因。结合基线的数据库回复和第 68 轮的握手、排队及应用扫描，区分已完成的显示请求和仍等待的 lsd.mapdb。保留 164.281 秒基线，未变更验收条件。

## 2026-12-28 04:46:00 +08:00 | 为大规模启动中的 LaunchServices 保留翻译工作集

第 69 轮确认 securityd 已成功建库。68、69 轮 lsd 先等待上游，随后扫描应用期间各回收工作集两次，仅读取 38、43 个应用的 Info.plist。对匹配平台签名、路径、身份的 D27AP lsd 在大规模启动中使用显示线程同级调度和低内存回退，保持轮询策略独立，不删减应用。已构建 70 宿主，原生测试通过，包含线程优先级恢复和压力阈值。

## 2026-12-28 04:47:07 +08:00 | 自动报告 LaunchServices 应用扫描与工作集回收进度

只统计已验证 lsd 目标镜像在 dyld 注册后、退出前成功打开的不同应用 Info.plist，分别记录首行、最后新路径行及回收次数。此字段不改变已索引、服务就绪或出帧验收。三项专项测试通过。回放 68、69 轮为 39、44 个，均回收两次。此前离线统计漏掉带空格的 Device Recovery Assistant.app，故修正上条记录的 38、43。

## 2026-12-28 04:55:11 +08:00 | 单独扩大全服务冷启动时 lsd 的翻译缓存

第 70 轮 171 个镜像核验，lsd 已无空闲工作集回收。前 39 个应用扫描约 45.57 秒，但上游等待导致 182.56 秒才开扫，最后仍只有 41 个。单独把大规模启动下 com.apple.lsd 的 TCG 缓存从 32 调为 128 MiB，日志记录生效值，其余守护进程和基线不变。132 项报告和回归测试通过，71 宿主已构建，效果待实机测量。

## 2026-12-28 05:05:05 +08:00 | 为初始化应用清单的 installd 保留启动调度资源

第 71 轮 lsd 以 128 MiB TCG 扫描到 46 个应用，等待 installd 取出首个请求约 33 秒，取出后约 2.4 秒返回。对大规模 D27AP 启动的安装服务单独设置与 lsd 相同的线程调度和低内存回退。抽出角色判定，限定平台签名、真实镜像路径、签名标识和用户组，未改动 guest 权限。第 72 轮宿主编译通过，原生测试覆盖角色误配、代理排除和线程优先级恢复。

## 2026-12-28 05:06:02 +08:00 | 按进程和执行镜像版本自动汇总启动 CPU 采样

复用 IUWP_PROFILE_TRANSLATION 的既有输出，将 launchd 和每个 worker 每次 exec 的最后一条完整样本放进 boot-timing.json。保留行号、主机 CPU、翻译、调度、等待和块数，避免相加重叠时间或用代理样本代替服务。四项计时测试通过，包括 exec 分界、错 PID 和尾部截断。

## 2026-12-28 05:20:27 +08:00 | 归档旧候选调试符号并记录存储对照条件

73 轮有 171 个服务镜像通过核验。偏好服务出现长写入等待，D 盘是 SATA 机械硬盘，C 盘为 NVMe。为进行同版本写入对照，已将 build 中此前生成的 52 个原生测试及历史候选 PDB 复制到 D:/iUWP-build/build/symbols-24C69-before49，按 symbols.csv 的原路径和 SHA256 核对后释放 1952542720 字节，C 盘剩余 2464944128 字节。保留全部可执行文件、固件、启动证据与回归基线。74 轮沿用 73 的宿主、根、时限和采样，只有新数据卷与证据目录放到 NVMe。

## 2026-12-28 05:34:58 +08:00 | 分段记录子进程启动和镜像装载耗时

74 轮文件同步相关时间窗缩短，但进程首采样推迟。75 轮因物理余量 2977 MB 触发保护停机，无残留。按 PID 和镜像版本采集进程创建至入口的年龄、准备、首镜像、引擎启动、CPU 设置和 process.load 耗时。保留显式挂起可能计入创建年龄的说明，exec 不重复计入初始阶段。已构建 76 宿主，134 项 Python 测试通过。

## 2026-12-28 05:44:04 +08:00 | 缩短大规模启动中普通服务进入宿主前的调度等待

第 76 轮非主动暂停子进程中 234/235 的最慢阶段位于宿主入口前。对普通调度类且已暂停待发布的真实服务，首次恢复前将入口线程临时提升一级，读完只读启动参数立即恢复，不延续到 guest 或显式挂起的进程。保留所有服务策略与任务发布规则。第 77 轮宿主构建通过，原生优先级恢复测试与 22 项 ARM64 短测均通过。

## 2026-12-28 05:51:15 +08:00 | 让大规模启动的非显示服务按首次图形命令申请 GPU 客户端

第 77 轮非挂起子进程创建年龄 P95 从 13.42 降至 7.59 秒，但 21 次 exec 装载落在 10.0–10.2 秒，其中包含 iconservicesagent。GPU 通道互斥等待恰有 10 秒上限，作为候选原因分离验证。仅在已验证服务、已就绪通道中推迟客户端分配，保留真实失败、独立客户标识、显示链和原基线。78 宿主构建成功，GPU 进程测试、GPU 面板及 DirectComposition 集成通过，D3D12 上传 0、CPU 回退 128、恢复 GPU 上传 0。测试报告设备色彩转换精度提示。

## 2026-12-28 06:00:04 +08:00 | 在全服务窗口启动阶段实测 GPU 清屏与像素读回

第 78 轮 10 秒 exec 长尾由 21 次降至零，但 backboardd 首次真实清屏约 10 秒返回失败。仅在大规模窗口启动时预先通过独立客户提交 1×1 红色清屏，核对 BGRA 读回并记录墙钟。来宾仍须自行提交清屏并验证像素，不返回缓存值或增加等待上限。按调用区分互斥等待和回复耗时。79 宿主构建成功，两项真实 GPU 集成测试通过，D3D12 零上传与 CPU 回退后恢复均已测试。

## 2026-12-28 06:00:43 +08:00 | 分别报告宿主 GPU 探测与来宾首次清屏

boot-timing.json 记录宿主读回结果和每个进程镜像版本的首次 1×1 清屏结果、锁等待、回复时间和调用次数。后续成功不覆盖首次失败，错 PID 不计入。留存旧日志兼容，不用清屏代替实际帧验收。六项计时测试通过。

## 2026-12-28 06:07:02 +08:00 | 汇总第 69 至 79 轮全服务冷启动实测

记录每轮并发上限、镜像核验、应用扫描及未完成原因，补充目录权限证据范围、CPU 计时口径和实际 GPU 探测。保留 164.281 秒回归基线和独立面板验收。

## 2026-12-28 06:18:44 +08:00 | 跟踪应用扫描后的系统框架和扩展索引进度

第 80 轮是独立的 480 秒诊断。177 个镜像核验且四个目标均通过，未出帧。lsd 在 251 秒前读完 76 个应用，480 秒时仍在扫描 340 个 ExtensionKit 扩展中的第 148 个。按五个目录分开统计已验证 lsd 成功打开的不同清单，区分缓存发布的 rename 和内容标记。保留已有应用扫描字段。四项专项测试通过，覆盖带空格、重复、错类型与嵌套目录。

## 2026-12-28 06:41:23 +08:00 | 扩展可选工作进程容量并限制空闲内存回收范围

81 轮原生 lsd 已生成双缓存并唤醒 SpringBoard，推进至 150 个事件。inboxupdaterd 的启动被 151 个有效子进程占满的表阻止。将可选容量上限增至 224，原默认和基线不变。只有超过原 176 上限且可用物理内存低于 8 GiB 时，才允许非关键空闲进程回收超过 40 MiB 的自身工作集。初版误影响旧配置，既有测试捕获后加上容量条件。136 项 Python 回归、Windows 原生内存、签名与容量测试通过，82 宿主已构建。

## 2026-12-28 07:03:53 +08:00 | 向工作队列交付宿主物理内存压力变化

按 Apple XNU bsd/sys/event_private.h 与 bsd/kern/kern_memorystatus_notify.c 对 EVFILT_MEMORYSTATUS 支持正常、警告、严重三种掩码及 EV_CLEAR。以宿主物理余量低于四分之一、八分之一作为本实现警告、严重阈值，恢复留 1/32 滞回，每秒采样。不伪造低交换空间、单进程或 MSL 状态，不强制终止进程。原生测试覆盖压力变化、恢复、过滤、禁用与启用、一次性事件和删除。83 宿主构建通过。

## 2026-12-28 07:05:57 +08:00 | 保留系统进程 execve 与 SETEXEC 前的客体工作目录

第 82 轮 192 槽位未满，195 个镜像核验、四个指定服务通过，SB 成功收取 inboxupdaterd 回复并实际 GPU 清屏，162 个事件无首帧。三个服务在 chdir 后被 xpcproxy 拒绝共 85 次。仅在同一系统进程内替换时传递已经由 VFS 解析的目录，保留普通 spawn 限制、文件动作、签名与凭据校验。新 ARM64 探针跨 /tmp 的 SETEXEC 与 /var/run 的 execve 验证相对路径读取，22 项短测与原生测试均通过。

## 2026-12-28 07:10:09 +08:00 | 识别全量 LaunchServices 双缓存及未补零的临时文件名

第 82 轮两份新索引都超过 3.5 MiB，普通缓存临时名为七位十六进制。仅对该索引将读取上限增至 4 MiB，超过 1 MiB 时要求双结束位置与文件长度严格一致。保留成功 rename、同容器路径、文件身份及非链接检查。四项专项测试通过，回放两份缓存均检出 InputUI、Preferences、Setup、Spotlight 的路径和标识符。

## 2026-12-28 07:13:54 +08:00 | 识别 24C69 watchdogd 的空 INFO_FILTER 段

第 84 轮 watchdogd 重复返回 ENOEXEC。对照 IPSW 中 152 字节加载命令及紧邻的 LINKEDIT，确认两者共享起始地址。仅在动态加载时接受准确配对的 __INFO_FILTER 和 __disable，保留原始命令与段序号，不映射空页。签名、身份、权限和启动约束均不变。Python 逐字节复核固件通过。新增交叉段名、偏移、大小、标志和直接加载拒绝测试，待串行冷启动结束后编译执行。

## 2026-12-28 07:15:18 +08:00 | 复用 LaunchServices 冷扫描的固定固件目录句柄

第 82 轮扩展扫描抽样有 30356 条带 ExtensionKit 路径的调用。复用只读固件 Applications、CoreServices 和 ExtensionKit/Extensions 的已验证父目录句柄，减少重复打开。不缓存 bundle、文件或 ENOENT，维持逐次校验和卸载释放。新增缺失后创建、移动 bundle、父目录锁定及重挂载释放测试。差异检查通过，待第 84 轮结束后运行原生测试并测量实际影响。

## 2026-12-28 07:19:54 +08:00 | 为已核验系统进程实现只读 CS_OPS_TEAMID 审计查询

第 84 轮 containermanagerd 的操作 14 原先返回 ENOTSUP。参照 Apple XNU bsd/sys/codesign.h 和 bsd/kern/kern_proc.c，从已通过静态信任校验的 CodeDirectory 读取 Team ID，随同一进程代次传递，不使用客体提供的值或代码签名标识替代。保留原审计令牌、同代进程、平台权限检查。空值返回 ENOENT，超过 63 字节拒绝而不截断。增加缺失、短缓冲、无效状态、超长、对端版本和 exec 后清除的测试。差异检查通过，原生测试待第 84 轮完成后运行。尚无证据表明该查询导致 appplaceholdersyncd 崩溃。

## 2026-12-28 07:44:31 +08:00 | 记录全服务长测索引交付、启动请求延迟与第 85 轮构建验证

第 84 轮 2100 秒超时，204 个镜像及四项必选服务核验成功，无稳定首帧，观测到 9 次表满。按相同 212 次等待比较两轮 SpringBoard 推进用时，确认 launchd 出队延迟需要单独定位。更新第 80 至 84 轮诊断和标准验收的区别。第 85 轮宿主 SHA256 98505AC047A7F28FDAD0D63D1877FEC9451356B58C96AA4219FB8A13839EBBB4。136 项 Python 测试、Windows native、inbox、签名测试全部通过，watchdogd 的 187920 个签名字节与 24C69 静态信任缓存相符。编译仍有原有 IME 初始化警告。

## 2026-12-28 07:46:10 +08:00 | 按系统调用统计 launchd 的调用次数、累计和峰值耗时

第 84 轮后期 launchd 中断处理耗时占比上升，现有统计无法区分具体调用。仅在启用计时及跟踪的 init 上下文按五秒采样窗口归集已返回的调用，记录耗时、次数和峰值，不记录参数。编号范围外合并到 INT32_MIN。boot-timing.json 追加 initTraps，旧样本仍可回放。计时包含宿主抢占及 trace，不计后续调度等待。7 项报告测试通过，覆盖多窗口累加和不完整记录。

## 2026-12-28 07:47:33 +08:00 | 限制扩展启动中 launchd 超期全量端口扫描的连续重入

第 84 轮后期 PID 1 每秒中断处理约 788 毫秒，未记录长期睡眠。原扫描从开始计时，超过 3 毫秒便可能连续全扫。仅在扩展进程表且已验证的 init 使用带唤醒事件的队列快照时，超期全扫从完成后再等 3 毫秒。真实事件可提前唤醒，定向接收和通知截止时间保留。每 128 轮记录扫描、超期、耗时、提前唤醒、监视端口和批次数，自动合入 boot-timing.json。8 项报告测试通过，新增原生时限与事件测试待第 85 轮结束编译。

## 2026-12-28 08:02:54 +08:00 | 将扩展启动的 launchd 混合端口快照合并至每批 1024 项

第 86 轮最后一分钟平均每次扫描 764 项、3.5 批，扫描约占 44.9%。新增版本化快照入口，只有扩展 init 且 DLL 提供该入口时扩大到 1024 项。原入口、旧桥接、普通进程和每个对象的发送监视上限保持 256，不消费消息。Rust 核心 42 项与桥接 37 项通过，同一宿主编译的端口测试分别配第 63 和 87 版 DLL，四种模式各通过，覆盖容量、跨批顺序及查询后接收。宿主 SHA256 9129EBBD2D336D01BF0202FC577846E1FD31D81EEC88D72463578E1A35402EF8。第 85、86 轮标准冷启动分别核验 179、180 个镜像，均未收到 batteryintelligenced 触发请求，尚无稳定帧。

## 2026-12-28 08:03:54 +08:00 | 让已发布的 persona 查询与文件系统写入独立进行

第 86 轮 launchd 的 1421 次 persona 调用累计 13.41 秒，包含轮询及宿主抢占，不能据此认定全部为锁等待。表仅追加且随启动映射释放。保留写入互斥，完整记录写完后用 release 发布条数，查询、枚举及 spawn 检查以 acquire 读取同一不可变前缀，不再等待文件系统共享锁。权限检查不变。新增未发布槽、前缀稳定性、容量和并发可见性测试，待第 87 轮结束运行。

## 2026-12-28 08:29:58 +08:00 | 区分启动端口首批、后续批次及回退调用的代价

第 87 轮 1200 秒长测核验 207 个镜像，四项服务全部出现，SpringBoard 166 个事件，AKS 查询成功，750.78 秒拿到索引，985.55 秒 GPU 清屏成功，未出帧。后期扫描约 1040 项，分两批。新增首批与后续批 RPC 次数、微秒、失败次数及发送者和一次性权利查询计数，保持旧日志兼容，避免将扫描总时间全部归因于第二批。9 项统计测试通过。第 88 轮构建、签名及 persona 并发测试、138 项 Python 与 22 项 ARM64 测试通过。

## 2026-12-28 09:09:41 +08:00 | 缩短数据卷打开时的元数据锁占用并处理长时间竞争

第 88 轮 PosterBoard 第 361 个同类请求 mkdirat 返回 EAGAIN，之前四轮合计 1443 次返回 EEXIST 并正常回复。随后服务 SIGTRAP，iconservicesagent 等待 PosterBoard，四条 SpringBoard 请求未获回复。文件元数据使用独立的 4 秒有界等待策略，与原调用方共用同一把锁，先让出线程再短睡。非创建打开先固定句柄和读取文件 ID，再取锁检查权限，创建、发布、截断与授权仍受保护，绝不抢占或跳过锁。1.8 秒竞争下 mkdir 正确报告 EEXIST，超时不夺锁且目录权限不变。Windows 原生与 inbox 测试通过，第 90 版宿主编译通过。

## 2026-12-28 09:13:21 +08:00 | 为扩展启动中的已验证前台系统应用分配显示线程优先级

第 88 轮 Setup 已启动，但 watchdog 终止前未抵达 CARenderServer 查询和 GPU 提交。沿用已有显示线程调度范围，只为已通过固件配置、身份和前台启动检查的系统应用设置，普通应用、服务、非平台进程及 64 槽基线均不变。退出执行作用域恢复原线程优先级，不改变客体超时和角色判定。新增角色正反例，待第 90 轮完成后编译验证。

## 2026-12-28 09:31:32 +08:00 | 协商 2048 项启动快照以合并 launchd 尾批

第 90 轮第 1140–1199 秒，平均每轮 1040 项。尾批约 16 项却耗 3.677 毫秒，占总扫描时间约 43%，累计两批均无失败。只在新版启动桥接上增加 2048 项入口，保留 1024 和 256 两个既有边界。宿主按实际导出选最宽可用批次。测试覆盖三档容量、跨边界顺序、拒绝过长请求，以及不消耗接收队列的语义。差异检查通过，待整机测试结束再编译。

## 2026-12-28 09:55:44 +08:00 | 为已验证的 SpringBoard 合并端口扫描并跟踪过期轮询

第 90 轮 Setup 发出 152 字节请求，SpringBoard 在 2030.62 秒已收取，约 2188.87 秒才释放回复权，晚于 2118.15 秒的看门狗终止。基线同阶段相邻时钟调用中位间隔 0.17 毫秒，第 90 轮 16.62 毫秒。对扩展启动中签名、身份及路径均匹配的 SpringBoard 启用与 launchd 相同的就绪快照、超期冷却及事件唤醒。新增按 PID 和镜像代次区分的 springBoardPolls。第 91 版桥接 42+37 个 Rust 测试通过，第 92 版宿主编译、Windows 原生、140 项 Python 测试及 256/1024/2048 三种桥接各四组 IPC 测试通过。

## 2026-12-28 10:19:25 +08:00 | 为扩展前台应用采用可唤醒的端口轮询并分代计时

第 92 轮 SpringBoard 成功回送 2380 字节，Setup 在 1027.37 秒唤醒并抵达 CARenderServer。到下一次向 profiled 发 532 字节请求耗时 42.97 秒，基线 4.25 秒。仅对已验证的前台系统应用启用超期冷却和批量查询，不更改看门狗、客体超时与服务策略。按进程、镜像版本及应用标识记录 foregroundPolls。11 项统计测试通过，覆盖切换身份后丢弃旧采样。

## 2026-12-28 10:20:15 +08:00 | 减少已具备事件唤醒的空闲后台队列重复扫描

第 90 轮 worker 日志的最后一组累计样本合计 15698432 次，已有 15005810 次到达 24 毫秒退避。仅在扩展后台服务连续 32 次快照没有排队消息、没有待处理权利变化且发送订阅得到确认时，将兜底轮询改为 48 毫秒。运行中仍每 3 毫秒检查事件，等待中的事件可直接唤醒。定向收件、显示应用和 launchd 不使用该退避。报告新增 extended 累计计数，11 项解析测试通过，加入唤醒、恢复与非空分支原生测试。

## 2026-12-28 10:42:27 +08:00 | 按回复端口关联并发的 SpringBoard 任务名请求

第 92 轮的 192 字节请求与回复之间穿插了另一线程的 524 字节消息。按 SpringBoard 本地回复端口跟踪，遇到同端口重用、提前接收或歧义记录拒绝采信，保留 RBS、版本和审计校验。增加交错成功和三个冲突反例，phase5a 全部 67 项通过。

## 2026-12-28 10:43:28 +08:00 | 重复检查 Mach 发送权时先核对上次命中的持有者

WSM 批量轮询和 no-senders 通知在同一把锁内遍历任务。每个端口仅记录上次找到的任务及名字或暂存位置类别，命中时重新验证对象和实际发送权，失效回退完整遍历，不缓存无发送者结论，不改变在途权利检查。新增名字重用、计数清零、暂存移动和任务退出测试。静态差异检查通过，等第 93 轮串行诊断退出后再编译和运行 Rust 测试，避免扰动计时。

## 2026-12-28 10:44:05 +08:00 | 记录 24C69 扩展服务验收及 Setup 等待链

整理 85 至 92 轮的限时、映像数、AKS 和 Setup 交接证据，说明 93 轮跟踪方法，区分映像加载、请求完成、清屏和系统面板。仅文档，已检查差异。

## 2026-12-28 10:55:28 +08:00 | 按 24C69 固件版本目录提取 IOKit 框架元数据

第 92、93 轮 identityservicesd 崩溃前重复查询 IOKit.framework。核对 OS 卷及 dyld 主缓存后，为公开 IOKit 框架保留 Versions/A 下 Resources/Info.plist 与 _CodeSignature/CodeResources，动态库继续使用缓存，不伪造顶层文件。真实 IPSW 单独提取 816 和 2941 字节两份 plist，标识为 com.apple.framework.IOKit，固件测试 19 项通过。崩溃因果待复测。

## 2026-12-28 10:57:34 +08:00 | 区分 WSM 启动轮询的锁等待与发送权查询耗时

93 轮 LaunchServices 扫描第 100 至 200 个扩展期间，三个进程的轮询同时变慢。仅在 IUWP_PROFILE_TRANSLATION=1 时对每个管道线程每 1024 次采样汇总锁外等待、持锁及其中发送权检查时间，释放锁后输出，无端口名或载荷。差异检查通过，待串行运行结束后与发送权提示一起编译。

## 2026-12-28 11:07:16 +08:00 | 在 IPC 等待报告中区分 XPC 握手超时与业务回复

第 93 轮 214 个真实映像通过，包括四项指定服务。AKS 成功两次，无稳定首帧。profiled 收到 Setup 532 字节请求前已有一条业务线程等待 tccd，后者 19 次在 setexec 之后因找不到配置退出。记录 52 字节握手、绑定、重试和后续可写通知，按映像分隔，临近 lookup 仅作线索。19 项报告测试通过。另验证 43+37 项 Rust 测试、四种 trust_ports 模式和此前 142 项 Python 测试，候选根新增两份 IOKit 文件并核验哈希。

## 2026-12-28 11:07:38 +08:00 | 为新发送权检查桥单独固定验收哈希

94 轮预检正确拒绝了与旧 transfer-routes 不符的新桥。为通过 Rust 和端口测试的候选 DLL 与 sessiond 单独增加互斥的 --sender-hints，保持原版哈希、路由追踪和基线标准不变。启动回归 20 项通过。

## 2026-12-28 11:09:13 +08:00 | 按 PID 汇总 WSM 锁等待和持锁窗口

分析器按 1024 次增量窗口累计，过滤无效计数及截断行，明确发送权检查属于持锁时间，管道时间不计入。12 项计时测试通过。另核对本地 24C69 dyld 主缓存映射对应的 .77 子缓存，两个相关调用地址均指向 Sandbox 名称，暂不能据此推断 0x16 的完整调用约定。

## 2026-12-28 11:19:13 +08:00 | 隔离 WSM 计时输出以保护启动身份记录

94 轮已验证 identityservicesd 通过 IOKit 框架检查点，未见原有崩溃。audiomxd PID119 成功 exec，但新增 Rust 计时输出插到 launchd 分段写入的 posix_spawn 中导致证据不可用。改为独占创建 boot-polls.log，报告优先读独立文件，避免重复统计。更新 sender-hints 候选哈希，保留旧版基线和验收要求。145 项 Python、80 项 Rust 及四类端口测试通过。

## 2026-12-28 11:24:31 +08:00 | 补入 24C69 D27 的 MediaToolbox 配置目录

IOMFB_FDR_Loader 访问 MediaToolbox 的 D27 配置时遇到 ENOENT。按已核对的 24C69 OS 卷为 D27AP 扩展根提取 D27 与 Default 两组共 14 份 plist，未扩大其他设备或基线的提取范围。新增相似目录拒绝用例，19 项固件测试通过。ioctl 和退出原因仍需独立核对。

## 2026-12-28 11:26:35 +08:00 | 合并独立 worker 的系统调用跟踪写入并记录 lsd 开销

95 轮独立轮询日志生成，audiomxd 通过，180 个映像核验成功，batteryintelligenced 未触发。RTX 3050 已选择，但 240 秒没有系统画面。仅在有独立磁盘日志的受控子进程合并同一次系统调用的多段写入，返回和休眠前刷新，保留标准输出和管道行为。记录 lsd 每个采样区间的系统调用开销和当前映像已计费指令，沿用原指令上限。优化版 x64 编译和 native_memory 通过，14 份媒体配置已在候选根核对哈希。

## 2026-12-28 11:27:12 +08:00 | 在启动报告中按映像版本汇总 LaunchServices 系统调用

仅将经过 PID、父进程、平台标记和路径匹配的 lsd 计时按版本汇总。拒绝回退的指令计数和越界耗时，避免跨 exec 混入其他任务，明确墙钟含抢占。计时测试 13 项和第 96 版宿主 cache 短测 22 项通过。

## 2026-12-28 11:39:55 +08:00 | 为非终端描述符实现 FIODTYPE 和 TIOCGETA 错误语义

第 96 轮确认 IOMFB_FDR_Loader 成功打开 D27/SubServerConfiguration.plist，随后退出 1。参照 XNU bsd/sys/filio.h、ttycom.h 和 bsd/vfs/vfs_vnops.c，现有描述符无 Darwin 设备驱动类型或终端属性，返回 ENOTTY，非法 fd 返回 EBADF，不写回输出缓冲。修正测试子进程继承控制台的前提。原生测试、146 项 Python 和新 x64 宿主编译通过，保留 imeCaret 原有初始化警告。第 96 轮 185 个映像，SB 41 个语义事件，RTX 3050 选中但无首帧。lsd 第 180 秒扫描到第 26 个应用，installd 对 252 字节请求取出前约 42 秒，处理约 1.5 秒。

## 2026-12-28 11:46:53 +08:00 | 记录全服务 93 至 97 轮实测与 Setup 阻塞证据

第 97 轮 240 秒标准验收核验 186 个服务映像，四个指定映像全通过，RTX 3050 已选中但没有系统画面，Setup 尚未启动。最低可用物理 5327 MB、提交 10740 MB，无进程残留。IOMFB 三组 ioctl 返回 0x19，工具仍退出 1。文档汇总冷启动开销和长测 tccd、profiled、Setup 时间线，保留 164.281 秒基线与同轮 180 秒零上传要求。

## 2026-12-28 11:51:32 +08:00 | 从 24C69 框架目录提取 Trial 默认参数

第 97 轮 destinationd 和 triald 都找不到 MapsSuggestions 的默认参数。扩展原有 OS 卷遍历，限定框架顶层、非空命名空间和精确 _fbs.bin 后缀，保留 APFS 普通文件及路径检查。Go 两套测试、固件 Python 19 项通过。真实 D27AP OS 卷共 87 份 161844 字节，候选根新补 75 份，其余 12 份哈希一致。MapsSuggestions 与独立提取的同名文件一致。

## 2026-12-28 11:52:33 +08:00 | 复用已验证的数据卷根目录以缩短容器创建路径

97 轮 lsd 到容器服务的 237 次请求中，含重命名的 48 个处理区间累计约 31 秒。将现有挂载根句柄用于系统卷 mkdir、删除、交换、重命名，仍逐次打开和验证所有可变子目录。root 原本只在直接父目录继承 ACL，跳过中间层无用的共享所有者查询。新增缓存命中后权限拒绝及目录重命名后旧路径不可见测试，mutations 通过。

## 2026-12-28 11:54:07 +08:00 | 提升全服务建库期间偏好和容器服务的线程调度优先级

lsd 和 installd 已提升调度优先级，却同步等待两个 cfprefsd 和两个容器进程。在扩展 D27AP 启动中仅为符合平台签名、有效状态、路径、标识和 root 身份的已执行映像提升一级 Windows 线程优先级，保留后台进程类和原有内存回收策略。新增未签名、代理、路径错配、移动用户反例，原生回归、146 项 Python 及 x64 宿主编译通过。

## 2026-12-28 12:00:56 +08:00 | 记录第 98 轮全服务启动与相同进度下的耗时对比

第 98 轮四个依赖进程的 index-provider 优先级标记均成功。与第 97 轮相比，第 180 秒应用扫描数从 38 增至 45，到第 76 个应用从 225.31 秒提前至 209.05 秒。installd 取出 252 字节请求前等待约 19.2 秒（此前 33.85 秒）。同进度下 lsd 到普通容器服务均有 199 次请求，接收到回复的累计区间约 37–38 秒降至 32–33 秒，不视为独占 CPU 或单变量因果。triald 对 MapsSuggestions 参数 stat 成功，未观测实际读取。185/724 个映像已核验，四个指定服务均通过。SpringBoard 41 个事件，末次等待 com.apple.dmd.policy；240 秒时限内未启动 Setup，RTX 3050 已选择但没有零上传系统画面。物理余量最低 3.98 GiB，提交余量的早期监测误用了虚拟内存上限，中途纠正为 CommitLimit 减 CommittedBytes，无法确认全程最低提交余量。正常预算超时，宿主无残留。

## 2026-12-28 12:09:19 +08:00 | 按数据卷文件身份保存容器元数据并补齐描述符扩展属性操作

第 98 轮容器服务 76 次 fsetxattr 均为 ENOSYS，核对固件指针为 com.apple.containermanager.identity。共用路径和 fd 校验与读写，单独保留每个已登记目录最多 512 字节的启动期原始值，沿用卷号、文件 ID 和创建时间，限签名和 root 身份匹配的两个容器服务。元数据不参与权限判定。补充 fd 创建、替换、删除、改名、只读挂载、非法标志和拒绝非容器进程写入用例。x64 编译通过（既有 4 项 imeCaret 警告），原生内存测试、146 项 Python 和 23 项客体短测通过。第 98 轮 dmd 已回包，SpringBoard 仍等待 lsd 264 字节映射请求，93 轮对应请求约 900.70 秒才收到映射，powerd 基线约 52.45 秒。

## 2026-12-28 12:10:01 +08:00 | 补充 D27AP 内存维护和无线服务的 Trial 参数筛选

第 98 轮 mmaintenanced、triald、analyticsd 和 wirelessinsightsd 查询三个固件目录中的默认参数失败。仅在完整 D27AP 24C69 模式枚举 KRExperiments.framework、WRM 和 WirelessInsights/TrialAssets，从直接子文件选取带命名空间的 default_factors_*.pb 与 *_fbs.bin，保留原有卷和路径检查。20 项固件脚本测试通过，覆盖目录越界、空命名空间、错误后缀和嵌套文件。第 99 轮维持第 98 轮固件根，待计时结束后再提取验证。

## 2026-12-28 12:11:32 +08:00 | 按执行映像记录启动期 CPU 与显式等待之外的最长采样间隔

第 98 轮 biomed 在 89.30 秒接管端口，119.02 秒才取 backboardd 握手，其间 25.2 秒的窗口只消耗 1.58 秒进程 CPU。沿用每五秒存活检查采样宿主缺页、驻留内存与 I/O，按映像版本比较相邻样本，记录扣除 CPU 和显式等待后的最大余量及对应行号。不扣重叠的翻译计时，不把软缺页或进程 I/O 等同于磁盘读取。14 项报告测试通过，覆盖旧记录、截断和驻留量下降。待第 99 轮结束后编译宿主。

## 2026-12-28 12:15:49 +08:00 | 提升扩展启动中 BackBoard 所等的移动 Biome 服务线程优先级

第 98 轮 backboardd 约 76.86 秒发出 432 字节请求，biomed 约 120.20 秒才取出。对照真实路径和签名标识，将有效签名、平台标记、非代理、UID/GID 均为 501 的 biomed 线程提升一级，保留普通守护进程回收和轮询策略。只对扩展 D27AP 启动生效，未改变任何服务的启动条件。补充路径、签名、组和代理反例。静态差异检查通过，原生回归和 x64 编译安排在计时结束后。

## 2026-12-28 12:23:11 +08:00 | 记录第 99 轮容器读回验证及第 100 轮构建

第 99 轮启动初期两套内存计数器偏差超过 5% 被守护停止，未计入验收。99b 用相同宿主与固件根，预检交叉核对，运行时使用 GetPerformanceInfo，最低物理 6.12 GiB、提交余量 9.94 GiB。两个容器服务 72 + 26 次 fsetxattr 都成功，126 + 75 次成功读回与前序设置路径匹配（已更正十六进制解析）。98 轮的 0x5d 是 ENOATTR。SpringBoard 第 41 个事件 193.85→175.21 秒，lsd 首次扫描 125.51→141.27 秒，180 秒扫描 45→38 个。核验 188/724，四项必需服务和 AKS 通过，预算退出 125，无 Setup，已选 RTX 3050 但未上屏。第 100 轮核对 launchd.plist 和 SystemVersion.plist 后提取六份默认参数共 3270 字节，与 IPSW 逐字节一致。原生测试、148 项 Python 测试与 x64 构建通过，宿主 SHA256 E3895436877C8936A5D237E8B5CECB58DDCF70196737E4E50D10E8B06CF8EC83。

## 2026-12-28 12:25:02 +08:00 | 允许全服务冷启动将新数据卷与日志放在不同磁盘

99b 中 cfprefsd 一次 9 秒等待覆盖多个 fsync，容器目录操作也慢。为隔离机械盘并发日志写入，增加可选 --fresh-data-dir，须从不存在的新目录开始，禁止嵌入固件或证据目录。保留默认路径和基线脚本原行为，未更改 FlushFileBuffers、服务策略或预算。两项针对性测试通过，覆盖路径隔离、拒绝复用和基线拒绝。

## 2026-12-28 12:30:44 +08:00 | 分进程采样建库依赖的系统调用并记录第 100 轮实测

第 100 轮 biomed 提升生效，BackBoard 首个 432 字节请求到回复上界 38 毫秒。SpringBoard 到事件 41 用时 148.17 秒，110.22 秒发出的 264 字节映射请求到退出仍未出队。180 秒扫描 41 个应用，lsd 11 次 fsync 共 4.398 秒。187/724 核验，四个必需服务及 AKS 通过，RTX 3050 选中，无稳定上屏和 Setup，预算退出 125，物理与提交最低 3.74 和 10.05 GiB。新增扩展模式下五种建库依赖的分映像系统调用计时，保留调用次数、总用时和峰值，避免把整个采样窗口归给一次操作。15 项计时测试通过，等待编译。修正 99b 读回总数为 201，早期脚本漏掉含十六进制字母的长度。

## 2026-12-28 12:31:22 +08:00 | 按采样期内的实际请求减少建库依赖的工作集反复回收

第 100 轮普通容器进程约 177.54 秒回收约 46 MiB，随后 5.43 秒发生 8570 次缺页并恢复约 33 MiB。仅为已匹配的偏好和容器进程统计采样期间是否收到有审计身份的 XPC 请求，繁忙时沿用关键进程的 4 GiB 低内存回退，下一空闲区间恢复普通策略。无需额外轮询，未调整轮询、请求分发和基线。增加请求计数变化与稳定、普通服务、Biome 和 lsd 的判断测试，计时结束后编译验证。

## 2026-12-28 12:38:36 +08:00 | 支持容器标识版本和 UUID 属性的独立读写与回收

核对 D27AP 24C69 缓存中的五个属性名。第 100 轮两个容器进程设置 identity 成功后共 396 次清理 identifier、schema-version、instance-uuid 和 uuid，原先均 ENOTSUP。以文件所有者记录和属性编号索引 8192 个共享槽位，按需分配，删除时清零回收，不存在返回 ENOATTR，池满 ENOSPC。测试覆盖五键互不覆盖、重复删除、跨目录回收及满池。原生内存、签名和 151 项 Python 测试、x64 构建通过，宿主 6325035ECE20064552044B73B6925152FB44819CA0614EF25077E93C5564FDB2。第 101 轮用相同宿主和固件根，仅迁移全新数据卷到 NVMe。11 次 fsync 总用时 4.3982→0.0345 秒，SB 事件 41 从 148.17→129.37 秒，但 180 秒扫描仍为 41。186/724 映像核验，batteryintelligenced 只到代理，AKS 成功，预算超时无系统画面或 Setup。物理 3.52 GiB、提交余量 9.84 GiB，未触发保护。

## 2026-12-28 12:39:24 +08:00 | 按固件目录补齐内存实验和无线服务的关联资源

第 100 轮 mmaintenanced、analyticsd 和 wirelessinsightsd 均已打开提取的默认参数，triald 对 com.apple.coreos.sysperf.KRExperiments.Trial.Default.pb 查询仍失败。核对 24C69 目录后将 KRExperiments.framework、WRM 和 WirelessInsights/TrialAssets 纳入已有服务树验证和提取，覆盖命名空间描述、参数、数据库模型与带宽表，去掉仅接受特定文件名的重复扫描。20 项测试通过，包含相似目录与路径穿越反例。待 102 轮结束后再更新候选根。

## 2026-12-28 12:48:43 +08:00 | 分解容器目录重命名的路径解析与宿主提交耗时

第 102 轮 99 次写入和 207 次读回成功，四个旧键共 396 次删除正确返回 ENOATTR。184/724 映像核验，AKS 成功，batteryintelligenced 尚在 xpcproxy 阶段，180 秒扫描 38 个应用。SpringBoard 的 264 字节请求未获回复，仍未启动 Setup，未出现系统上屏。预算退出 125，物理余量 3.65 GiB、提交余量 9.79 GiB。普通容器进程 74 次 rename 累计 29.802 秒，故对启用计时的建库服务按成功调用记录源与目标查找、NT 提交、释放句柄和日志刷新，报告统计累计及最慢的完整记录，不记录路径与属性值。新增 IPSW 三棵服务目录 35 文件逐字节核对共 88079 字节，新增 27 份。目录操作原生测试、152 项 Python 测试、x64 构建通过，保留既有四条 IME 警告。

## 2026-12-28 12:57:07 +08:00 | 记录第 98 至 103 轮回归及冷启动阶段对照

第 103 轮核验 186/724，四项中 batteryintelligenced 未核验，AKS 成功，未上屏或进入 Setup。第 180 秒扫描 43 个应用。普通容器服务 70 次成功 rename 中 NT 调用累计 32.567 秒，前 76 个应用相关的 48 次合计 19.384 秒。独立夹具复用同一 dataRename，空闲时每盘 64 次提交，C 盘 63847 微秒、D 盘 41923 微秒。记录证据范围、基线、独立数据卷用法和计时局限。

## 2026-12-28 13:07:07 +08:00 | 按 24C69 的网络服务账户执行 symptomsd 并校验代理审计身份

第 104 轮日志迁到 NVMe。四项要求和 AKS 均通过，191/724 已核验，528 个未见尝试，五个代理未到目标映像。SpringBoard 118.53 秒到事件 41，180 秒扫描 40 个应用，205.32 秒到第 76 个，仍无系统画面或 Setup。symptomsd 的代理 setgid(24) 失败。核对 launchd、DarwinDirectory 账户与附加组 250/299、实际 CodeDirectory 和静态信任缓存，新增固定路径和标识绑定及 WSM 代理降权，禁止混合 ID、跨程序和额外组。网络仍关闭。加入 --symptomsd-role 专用桥哈希，保留旧桥和基线。43 + 37 项 Rust 测试、22 项运行配置测试和原生签名测试通过，已核验目标 35120 个签名字节。

## 2026-12-28 13:08:59 +08:00 | 将冷启动图标服务纳入应用建库依赖调度

第 104 轮 lsd 的首个图标请求从约 81.96 等到 109.77 秒。仅将扩展启动中平台签名、有效状态、路径、标识和 276 账户都匹配的 iconservicesagent 纳入建库依赖调度，保留代理与其他账户的普通调度和原有服务策略。新增路径、组、签名与代理反例，原生内存测试、153 项 Python 测试和宿主编译通过。第 105 轮宿主 832A81F7AC1347007CB1144BCA1F124332024AC079363EE463A99329F80E8BC8。

## 2026-12-28 13:27:54 +08:00 | 梳理 Phase 5A iOS 现状与第 104–106 轮证据

新增 docs/phase5a-ios-status.md，从项目首页、阶段手册和 iOS 实测文档链接。分开记录预置主屏触控、“设置”界面、GPU 直显、精简基线和扩展冷启动，避免将不同配置的单项结果合并为整体验收。第 105 轮的第 41 个事件与另两轮不同，改用 lsd 按应用首次打开 Info.plist 的时刻比较。三轮 180 秒扫描数分别为 40、20、57，映射请求 32435、29330、23315 均仅见入队。第 105、106 轮为采集器超时，未确认宿主退出码。列出后续映射、Setup 与主屏往返的检查顺序。

离线复核本地报告、进程与路由日志、候选运行文件哈希，复算精简基线 164281 ms。22 项启动回归单测通过，文档链接、PowerShell 示例语法及差异检查通过。仅更新文档，未重跑固件冷启动。

## 2026-12-28 15:37:29 +08:00 | 落实阶段 A 计时与启动模式、E3 系统子进程网络传递及 B1/B3/E1/E2 首轮核查

按仓库根目录两份 Phase 5A 清单启动实施，保留完整 System Mode、原版启动策略及权限检查。

- **A3 正常时钟记录**：`iNT/src/main.cpp` 在 `--boot --trace` 下不再仅于除数大于 1 时输出倍率，改为始终打印 `boot-clock divisor=%u`（默认 `1`）；`iNT/tests/test_boot_timing.py` 新增 `divisor=1` 区间解析与运行中切换倍率拒绝测试。
- **A1/A2/C2 启动用例、数据卷隔离互斥与单调计时**：`iNT/tests/phase5a.py` 新增 `--boot-mode {manual,skip-setup,reuse-data}`、`--data-dir`、`--network {off,loopback,client}`（除数 > 1 仍强制 `off`）。新增跨进程非阻塞排他文件锁（`lock_system_data`，按规范路径哈希到临时目录）拒绝并发写入同一数据卷；`skip-setup` 仅写入 `com.apple.purplebuddy.plist` 必要完成键与 `com.apple.migration.plist`，不覆盖语言、锁屏、`CAEnableDeepFramebuffer` 或 `IconServices` 标志；`reuse-data` 禁止重播初始化参数并保留既有数据。新增 `timing` 单调时钟分段（`prepMs`、`guestRunMs`、`verifyMs`、`totalMs`、`operable: false`）。`iNT/tests/test_phase5a.py` 增加对应单测。
- **E3 系统子进程网络模式传递**：`iNT/src/darwin/process.hpp`、`iNT/src/darwin/system_process.hpp` 与 `iNT/src/main.cpp` 补齐系统子进程 `state.networkMode` 校验与传递，仍要求合法枚举且在缩放时钟（`divisor != 1`）下拒绝非 `off` 模式。
- **B1/B3 证据对齐**：第 106 轮 `workers/27.stderr.log` 第 8478 行与 `boot-routes.log` `seq=23315` 显示 SpringBoard 的 264 字节 `com.apple.lsd.mapdb` 请求已入队且 `carrier=121/243`；`lsd`（PID 121）截至 240 秒采集器超时仍停留在 `/System/Library/PrivateFrameworks/Accessory*.framework` 扫描，尚未生成 `.csstore`。其 182.04 秒采样中约 30 秒（33→63 秒）等待 `installd`（PID 182：启动延迟 7.01 秒、加载 2.93 秒、xpcproxy 10.96 秒、主体 16.33 秒），随后与 `containermanagerd`（PID 69）等同步交互。`containermanagerd` 72 次目录改名中 `source_us` 最大 1.0 ms、`target_us` 最大 11.5 ms、`cleanup_us` 最大 4.4 ms，而 `commit_us`（`NtSetInformationFile(FileRenameInformationEx)`）在 D 盘 HDD（第 105 轮 21.51 秒、p90 1086.4 ms）与 C 盘 NVMe（第 106 轮 22.88 秒、p50 6.8 ms、27 次 117–1611 ms）上呈同量级双峰长尾，空闲目录改名中位数为 1.39 ms（最大 5.84 ms）。另记录 263 次初始 `workerLoads` 合计 `creation_age` 1105.9 秒、`image` 192.2 秒、`load` 314.9 秒，以及宿主存在 `HipsMain`（火绒安全，累计 CPU 48019.5 秒）可能参与实时文件监控，未触碰任何安全软件。
- **E1/E2 应用与签名核查**：`build/full5a-bundles-24C69` 中 `Preferences.app`（`com.apple.Preferences`）、`MobilePhone.app`（`com.apple.mobilephone`）、`Setup.app`（`com.apple.purplebuddy`）具备主程序与清单；`MobileSafari`、`Photos`、`MobileNotes` 仅在 `System/Library/AppPlaceholders/` 存在占位清单与资源，缺少主程序。`StaticTrustCache` 核验三款已存在应用均为 `hashType=2, flags=0, category=14`，其中 `MobilePhone`（CDHash `986b051b1a983c4e5699e80e82c1280835ba016a`）声明 `com.apple.private.security.container-required=true`（不同于 `Setup`/`Preferences` 的无沙盒系统容器），暂不直接加入 `boot_signing.hpp` 白名单。
- **回归夹具修复**：`iNT/tests/cache.py` 的 `test_boot_rejects_unrecognized_exec_constraint_profile` 补建 `data/run` 目录以匹配既有 `spawn.c` 对 `/var/run/exec-proc-identity` 的写入。

验证：`./build.ps1 -Target iNT` 通过（宿主 `734C0ED8CEDB59DA9FF0E30E4798F7DA4DEC24C9984B5863C0A083C9A1A2403C`，仅保留既有 4 条 IME 警告）；`./test.ps1 -Suite Phase5Infra` 通过；`./test.ps1 -Suite Phase5A` 全 6 项通过（`07537a86-0027-45b3-a774-7d53b1f72e71`）；`test_boot_timing`、`test_boot_ipc_waits`、`test_boot_regression`、`test_phase5a` 共 128 项 Python 单测通过。未重跑完整 24C69 冷启动。

## 2026-12-28 16:17:00 +08:00 | 合入并行 Swarm 全阶段改动（B–G）并缓存静态信任库校验

以 `b6712f1` 为基准并行完成 5 个分支并全部零冲突合入 `main`：

- **B2/B3/B4 启动性能与审查（`f3664f7`）**：只读确认 `iNT/tools/wsm/phase3/bridge.rs` 仅为 FFI 封装，接收权移交与唤醒位于 `core/ipc/src/ipc/kernel/{queue.rs,bootstrap.rs,kernel.rs}`；记录 `notify_no_senders`、`send_possible`、`kill` 备份端口及 `expire_timers` 使用 `push_back` 的后续项。实测 `FileRenameInformationEx` 与 `FileRenameInformation`（非存在目标 200 次）仅差 0.038 ms（0.949 vs 0.911 ms），证实第 106 轮 21–23 秒长尾在内核提交而非 `mutations.hpp` 冗余查找。`iNT/src/loader/cache.hpp` 改为单句柄 `FILE_FLAG_OPEN_REPARSE_POINT` 校验（减少 173→87 次路径 open/stat，热构建 **18.043→9.883 ms，1.83×**）；`iNT/src/loader/sysroot.hpp` 为 System Mode 增加按文件身份校验的 `thread_local` 共享缓存与 `dyld` 复用（跨 `exec` **11.367→0.965 ms，11.8×**）。新增 `iNT/tests/loader_cache.cpp`。另在 `iNT/src/security/boot_signing.hpp` 缓存 `BootTrust::matchesSystemLaunchProfile()` 的 SHA-384 校验结果，避免每进程重复计算 4–5 次。
- **C1 跨冷重启持久化（`e86b705`）**：在 `iNT/src/vfs/boot_memory.hpp`、`iNT/src/vfs/files.hpp`、`iNT/src/darwin/process.hpp` 实现按 `--system-data` 隔离的 `.iuwp-boot-memory.bin`（`IUWPBM01` v1、48B 头、CRC32、卷序列号绑定、上限 6 MiB、原子临时文件+`MoveFileExW` 替换），仅持久化 `timezoneLinks`、`FileOwner`、`GroupAcl`、备份属性及 5 项 MCM 容器标识，拒绝客体（含 root）访问并在枚举中隐藏；锁、信号量与共享内存保持单次启动临时态。新增 `iNT/tests/native_memory.cpp` 跨进程 NTFS 身份往返、双卷隔离、池上限与 26 项损坏拒绝测试。
- **D1/A2/G1–G3 审计与验收矩阵（`0562c53`）**：新增 `docs/phase5a-d1-tccd-audit.md`，确认第 104–106 轮 `tccd` 全部因 `__mac_syscall("Sandbox", 0x16)` `ENOSYS` 及缺少 `com.apple.tccd.sb` 中止（第 104/105/106 轮分别为 15/11/13 次），`phase5a.paths` 与全部 `*24C69*` 根均缺该文件；精简基线禁用 `tccd` 后 `Setup` 仍可启动，第 93 轮 `Setup -> profiled` 532B 超时不能仅归因于 `tccd`。新增 `iNT/tests/boot_acceptance.py` 与 `iNT/tests/test_boot_acceptance.py`，解析窗口/绘制/输入/响应标记、按 3 次独立重复计算最慢值、拒绝混算缩放时钟或跨轮拼凑、独立输出 F3/D2 与八款应用矩阵。
- **E1/E2/E3 应用盘点与联网测试（`f31b973`）**：新增 `docs/phase5a-apps-inventory.md`，完成 32 个 `*24C69*` 目录核查；`Preferences`、`MobilePhone` 具备主程序，`Safari`、`Photos`、`Notes` 仅占位无主程序。核实 `MobilePhone`（类别 14、`container-required=true`）因缺少容器强制入口校验、5 项 app-group 与 4 项存储授权及电话后台守护进程，维持 `boot_signing.hpp` 失败关闭并在 `iNT/tests/codesign.cpp` 补回归断言。新增 `iNT/tests/test_system_network.py` 实测 `iuwp --boot` 下 PID 1→PID 2 的 `off`/`loopback`/`client` 与缩放时钟拒绝行为。
- **F1–F4 System Mode IPA 队列（`78edf97`）**：新增 `iNT/tools/system_ipa.py`、`iNT/tests/test_system_ipa.py`、`docs/system-ipa.md` 并在 `wsapple.ps1` 增加 `system-ipa` 入口（保持 `ios`/`ipa`/`macos` 不变）。复用 `ipa.py` 预检、与 `phase5a.py` 一致的数据卷锁及环境 ID 绑定，严格区分热安装/关机导入、显式 LaunchServices 登记确认门禁、4 类失败阶段、中断恢复与幂等重试。本地确认 `Calculator.ipa` 与 `FileManager-unsigned.ipa` 位于 `.cache/roadmap-*` 且通过预检，未见 `交路查询`（`moe.railway.ios`）。

集成验证：`./build.ps1 -Target iNT` 通过（宿主 `7B7F36A702B622BF1EAF633E97E118354149AA024021FC07D50CBEA41BAC6D60`，仅既有 4 条 IME 警告）；`iuwp.exe --check-system build/full5a-bundles-24C69` 退出 0；`./test.ps1 -Suite Phase5Infra` 8/8 通过（`90e21272-b437-4f6f-ab5b-184ca70966d1`）；`./test.ps1 -Suite Phase5A` 6/6 通过（`78cfda0d-4b2f-440e-9cf3-374f49f2b07f`）；148 项 Python 单测（`test_boot_*`、`test_phase5a`、`test_boot_acceptance`、`test_system_ipa`）、`test_system_network.py` 4/4、`ipa.Launcher` 26/26 以及原生 `codesign.exe`、`loader_cache.exe`、`native_memory.exe`（含 26 项损坏拒绝）全部通过。未重跑完整 24C69 冷启动，完整 180 秒交互验收与八款应用联调仍待后续实测。

## 2026-12-28 17:26:46 +08:00 | 第二轮 Swarm 合入、24C69 IPSW 核查及第 107–109 轮冷启动实测

以 `28c5f38` 为基准推进第二轮 Swarm 并全部合入 `main`（当前 `49db707`）：

- **F3 宿主生命周期接入（`b77e4d9`）**：`iNT/tests/phase5a.py` 在数据卷存在 `iUWP/ipa-queue/environment.json` 时自动执行 `recover_queue`、`get_status`、`begin_session` 与 `finally` 中的 `end_session`，并记录 `ipaQueue`（无队列时保持零创建、`hasPendingIpa: false`）；`iNT/tests/boot_acceptance.py` 自动按 `hasPendingIpa` / 待安装数量分离干净冷启动与带待安装项冷启动。
- **E2 `MobilePhone` 强制容器支持（`64d8127`）**：`boot_signing.hpp`、`process.hpp`、`system_process.hpp`、`main.cpp` 新增 `requiresContainer` 与规范 DER 布尔解析，仅为固定 CDHash（`986b051b1a983c4e5699e80e82c1280835ba016a`）的 `MobilePhone`（类别 14、`container-required=0x01:ff`）启用强约束：拒绝空容器、空/不匹配 `signingIdentifier` 与错误 `MCMMetadataContentClass`，`Spotlight` 与其他未核验类别 14 映像保持拒绝；app-group 与私有存储授权及电话后台守护进程仍列后续。已对真实 24C69 `StaticTrustCache`（3,854 项）与 6,928,032 签名字节完成校验。
- **B2 `core/ipc` 漏唤醒修复（`6049295`）**：修复 `notify_no_senders`、`send_possible`、`kill` 备份端口 `port_destroyed`、`expire_timers` 的 `push_back` → `enqueue`（补齐 0→1 唤醒信号），修复 `kill` 备份移交清 `port.wake`、`Request::TimerCreate` 绑定 `wake`、`check_in`/`park_service` 更新/清理 `port.wake`；`wsapple-ipc` 48/48 Rust 单测通过（待重编译并固定新 `iuwp_phase3.dll` 哈希后纳入冷启动）。
- **C1 持久化性能与无符号 Darwin ID 修复（`5e4e1ce`、`49db707`）**：
  - 增加 160 位状态指纹严格跳过 no-op、跨进程 250ms 合并落盘、目录 ID 缓存与限频 `stderr` 错误日志，500-owner 微基准 `2485.35→40.83 ms`（**60.9×**，突发写入 **916×**）。
  - 第 108 轮实测捕获真实缺陷：`containermanagerd_system` 调用 `fchown(3, 0xfffffffe, 0xfffffffe)`（`_nobody`）与 `chmod_extended(..., 0xffffff9b, 0xffffff9b, ...)` 触发 `maxOwnerUidGid=INT32_MAX` 拒写并造成 850+ 次重试。在 `49db707` 将上限改为 `UINT32_MAX - 1u`（继续拒绝 `UINT32_MAX` 哨兵）并加入指数退避（1s→30s），`native-memory.exe` 与 `--check-system` 通过。
- **D1 / E1 本机 24C69 IPSW 直接核查**：通过 `iuwp-firmware.exe` 只读探测 `build\manager-full-ipsw-c4b0b45\iPhone14,7_27.3_24C69_Restore.ipsw`：
  - `com.apple.tccd.sb` 在 `OS`、`Cryptex1,AppOS`、`Cryptex1,SystemOS` 三卷中**均不存在**，证实 `tccd` 依赖 `__mac_syscall("Sandbox", 0x16)` 内核策略；已更新 `docs/phase5a-d1-tccd-audit.md`。
  - `MobileSafari.app`（`9448b15e…`）、`Photos.app`（`58498bc5…`）、`MobileNotes.app`（`5afbcc5f…`）均真实存在于 `OS` 的 `private/var/staged_system_apps/`（共 50 款，三款均属约束类别 **`16`**），已只读提取至 `build\staged-apps-24C69`（23.72 MB）并更新 `docs/phase5a-apps-inventory.md`。至此 8 款目标应用中 7 款已在本机核实，仅 `交路查询`（`moe.railway.ios`）缺失。
- **C 盘空间清理**：按用户确认删除 `build/firmware-preparation-7frnr50j` 及 `.cache/` 下 8 个重复 sysroot/缓存目录，释放 **56.96 GB**（`C:` 可用 `0.55→57.51 GB`）。
- **集成验证（`5e4e1ce` / `49db707`）**：`./build.ps1 -Target iNT` 通过（`49db707` 宿主 `ADDDC5C37D60FB454EC984F8565DA0EFEDC830755DFB14C8158A3E76DA729DCA`，仅 4 条既有 IME 警告）；`Phase5Infra` 8/8（`17a3103c-b851-466b-a6ca-acb27001501e`）、`Phase5A` 6/6（`a1df877d-665b-434d-8b59-124e33634d86`）、178/178 Python 单测、`wsapple-ipc` 48/48、`native-memory.exe`、`mutations.exe`、`codesign.exe` 全通过。

### 第 106 vs 107 vs 108 vs 109 轮完整冷启动对照（`divisor=4`, `network=off`, `process-limit=192`, 240s 预算）

| 指标 | 106（旧宿主，C:） | 107（28c5f38，C:满盘） | 108（5e4e1ce，D:） | 109（49db707，C: NVMe） |
| --- | ---: | ---: | ---: | ---: |
| 退出分类 / 退出码 | `collector-timeout` / None | `collector-timeout` / None | `budget-timeout` / 125 | **`budget-timeout` / 125** |
| 已核验映像 / 724 | 186 | 162 | 168 | **182** |
| 四项指定服务 | T/F/T/T | T/F/T/T | T/F/T/T | T/F/T/T（0 崩溃） |
| 180s 扫描应用 / 第 76 个 | 72 / 未到 | 13 / 未到 | 11 / 未到 | **55 / 未到** |
| `lsd` elapsed / cpu / wait | 182.0 / 77.7 / 93.1 s | *(未开 profile)* | 147.6 / 21.3 / 100.4 s | 155.5 / 39.9 / **109.9 s** |
| `workerLoads` initial `image` 合计 / 中位 | 192.2 s / 84.1 ms | *(未开)* | 127.9 s / 48.0 ms | **64.1 s（-66.6%）/ 27.9 ms** |
| `workerLoads` initial `load` 合计 / 中位 | 314.9 s / 878.1 ms | *(未开)* | 444.9 s / 66.2 ms | **261.4 s / 420.9 ms（-52.1%）** |
| `cm` / `cm_sys` rename 提交耗时 | 22.88 s / 14.02 s | *(未开)* | 13.90 s / 8.79 s | 27.36 s / 10.51 s（中位 3.2 ms） |
| `.iuwp-boot-memory.bin` | 无 | 29,566 B（+114.3s 停更） | 11,442 B（+92.2s 停更，850+ 错） | **160,999 B（+241.6s，3,317 owners / 78 ids，0 错，0 `.tmp`）** |
| SB `com.apple.lsd.mapdb` | `seq=23315` 仅入队 | `seq=23788` 仅入队 | `seq=29191` 仅入队 | `seq=25284` 仅入队 |

注：第 109 轮 `owners=3,317` 已占 `ownerLimit=8,192` 的 40.5%，后续完整应用 `reuse-data` 复测需留意容量余量；`lsd` 70.7% 时间处于等待、`cm`/`cm_sys` 内核重命名合计仍占 37.9 秒，仍未到达 `.csstore`、Setup 与 180 秒交互验收。

## 2026-12-28 23:01:24 UTC+08:00 | Phase 5A 独立数据卷采证与第 116 轮正常时钟启动

接手 Antigravity f40313c5-cc88-472e-a450-4abd4201c2b3，基线 a02903d。第 116 轮使用 build/full5a-bundles-24C69、regression-24C69-all113-prio、新建 phase5a-var-116、手动设置、divisor=1、192 进程、断网、390×844@3 可见窗口，未禁用作业或预置主屏。180 秒预算，采集器超时（guestRunMs=191832.945，未取得宿主退出码）。158/724 映像验证，未见有效窗口首帧。build/phase5a-all-116/workers/110.stderr.log 第 24293 行记录 SystemDataOnly 索引替换，未见主索引替换。boot_ipc_waits.py 给出候选链 27 → 22 → 110 → 100，仍需路由核实。

发现独立新卷和复用卷的文件复核仍在证据目录下查找 var。将持锁期间选择的实际数据目录传入 inspect_boot 与 inspect_worker，统一从该卷读取 CSStore 和 SpringBoard 图标状态。保留原有重解析点、硬链接、大小、身份与格式校验，禁止借用其他卷的结果。在 test_phase5a 加入同名文件内容不同及缺文件不回退的用例，73 项测试通过。固件、数据卷、日志仅保存在本机。

## 2026-12-28 23:07:29 UTC+08:00 | Phase 5A 窗口响应计时、GPU 后端与索引进度

桌面宿主为成功提交的 F8 上滑记录 GetTickCount64，采集器在接受请求时读取同一个 Windows 单调时钟。首帧须匹配完整的 backboardd 帧标识。手动设置关联上滑后的 Setup 合成更新、SpringBoard 通信与后续帧，跳过和复用路径使用已验证“设置”往返中的返回主屏操作。保留窗口相对计时供诊断。正式判定要求请求相对的首帧、动作、响应时间有序且响应小于 180 秒，正常时钟与日志匹配，禁止把普通动画或精简作业策略算作达标。测试动作仍需实际触发，人工等待也会计入时间。

boot_acceptance.py 从 phase5a.json 的已核验 lsd 实例读取扫描和两类索引替换行号，单独呈现各 PID。第 114 轮的 /Applications 与 ExtensionKit 直接子目录分别见 76、179 份不同清单，范围小于递归包统计。第 116 轮这两类均为 0，路由 seq=37887 对应 lsd 110/217 到 cfprefsd 100/186 的 360 B 请求，只见入队，不能据此断定死锁。GPU 后端按同帧标识报告。新编 system_gpu_panel.exe 绑定第 113 轮 wsm_reims.dll，应用和系统面板均走 D3D12，系统 GPU 上传 0 B、CPU 回退 128 B、恢复 GPU 0 B。ReIms 提示颜色转换精度差异。第 116 轮完整系统只见探针，尚无真实窗口上屏证明。

验证通过 x64 编译与 --check-system（既有 IME 警告）、test_phase5a 73 项、test_boot* 76 项、Phase5Infra 8/8。Phase5A 首跑 5/6，原有宿主在未开 trace 时将正常清理死槽的日志写到 stderr，下一项修复。新 F8 时序用合成会话覆盖，完整固件尚未到达可触发上滑的阶段。

## 2026-12-28 23:09:58 UTC+08:00 | BootMemory 清理日志与正常时钟启动证据复核

Phase5A 的 boot-abi 在 test_boot_nested_spawn 进程限制 2 和 12 时失败。前一轮删除标记文件后，下一次挂载正常回收一个归属记录，未开启跟踪也会写 stderr。将 init 的 image.trace 传至 BootMemoryPersistence::load，只在跟踪时报告成功回收的计数。保持清理、压缩、持久化写回与损坏警告逻辑不变。保留原有标准错误为空的断言，并增加 --trace 下仍能观测清理的复用卷测试。

重新编译 x64 宿主与 native-memory.exe，--check-system build/full5a-bundles-24C69 和原生内存测试均退出 0。Phase5A 6/6 通过（959285e9-87d1-40ab-9f55-bab4a2bbee99），Phase5Infra 8/8 通过（d362ee3b-6151-4660-aef1-dfdbbff3a88e）。编译仍有既有初始化警告。

更新 docs/phase5a-ios-status.md，核对第 116 轮 launchd 时钟与 lsd 第 24291、24294 行，SystemDataOnly 索引替换发生在首次采样后 184.109 至 184.457 秒之间。主索引与 SpringBoard 有效映射仍待查。第 116 轮使用改动前宿主，未把单独的 GPU 测试计入整机成绩。

## 2026-12-29 00:48:51 UTC+08:00 | Phase 5A 第 117、118 轮宿主启动拥塞

第 117 轮使用 regression-24C69-all113-prio，第 118 轮使用当前源码重新编译的 x64 宿主和同一套运行库。两轮均设置宿主 IUWP_PROFILE_TRANSLATION=1，24C69、手动首次启动、独立新卷、完整作业、正常时钟、192 槽、180 秒、断网、390x844@3 窗口。原始证据在 build/phase5a-all-117 和 build/phase5a-all-118。第 117 轮宿主 SHA-256 前缀 ddd36d17，第 118 轮 53121dfd，桥均为 751e55a8。

第 117 轮约 120 个 iuwp 同时有 149 个 conhost，结束后回落至 28。CREATE_NO_WINDOW 仍分配隐藏控制台。仅对 launchd 直接创建且 stdout 和 stderr 均指向磁盘或管道的系统服务使用 DETACHED_PROCESS，继续显式传递句柄，保留其他启动路径和调度策略。第 118 轮采样到 163 个 iuwp 时仅 32 个 conhost。

按 launchd 日志成功返回的 suspended=0 和子进程初始 xpcproxy 镜像关联，计算返回后下一条时钟至子进程首个 trap[-3] 的延迟下界，24 MHz。完整样本 209 → 216，中位数 4.743 → 1.939 秒，P90 9.63 → 5.97 秒。按 phase5a.json 尝试 PID 匹配两轮共有的 167 个服务标签，每个标签取最后一个有数据的样本。146 个更快，中位数 4.464 → 1.384 秒。创建至宿主入口中位数 2.291 → 0.135 秒，仍含恢复线程前的时间。load_us 中位数 460 → 674 毫秒，包含 DLL 与 IPC attach，后续需关注该阶段。单次对照不能排除宿主负载波动。

lsd 112、125 的第一份 /Applications 直接子包 Info.plist 成功打开时间分别约 149.65、142.85 秒。按 launchd 首个采样起算，180 秒内去重 18 → 12，含超时后日志 19 → 16。自动映像核验 147 → 139（共 724），路由行插入启动记录影响识别，例如第 117 轮 PID 112。两轮均 budget-timeout 退出 125，无面板首帧。此次改善集中于进程入口，未证明整机吞吐提升。

x64 编译和 --check-system 通过，保留既有 IME 初始化警告。Phase5A 6/6 通过（12bcf551-a6c2-42b1-a661-f966175695b7）。

## 2026-12-29 01:09:32 UTC+08:00 | Phase 5A 用户态运行成本与架构评审

按“完整保留原版 Apple 用户态，减少 Windows 承载成本”的方向整理 [架构提案](docs/phase5a-runtime-design.md)，更新工作区和 iNT 的架构入口及 [Phase 5A 证据](docs/phase5a-ios-status.md)，修正迁移后的共享消息队列链接。保留每个客体进程独立的 Windows 进程、原位 exec 和审计版本演进。先解耦验收事件、低频计数与逐调用跟踪，再用同一构建检验进程入口加快后是否在首次连接处积压。文档列出等待通知、按需加载、只读固件索引和执行器优化的验证与回退条件。拆分宿主及一次性预热留待证据支持。

只读复核第 114、117、118、119 轮本地日志和第 118 轮 PE 导入。第 117、118 轮共同 167 个服务标签的 attach_us P95 从 33.552 增至 1,691.794 毫秒，限两轮目标映像均核验的 115 个标签时仍有长尾。第 119 轮为独立诊断构建，194 份已输出的首次连接记录中有 74 份超过 10 秒，无法据此判断开关日志的独立效果。未把跨进程墙钟之和计为 CPU 或启动耗时。

使用 PowerShell 7 和 iNT 本地 Python 环境运行 test_boot*.py 76 项、test_phase5a.py 73 项，全部通过。检查五份架构与状态文档的 118 处本地链接、表格和代码围栏。仅修改文档，未改运行时、启动策略或采集器，未启动新固件测试，180 秒交互目标仍未通过。

## 2026-12-29 01:39:01 UTC+08:00 | iOS 总体架构与性能方向

核对 origin/main 与本地同为 a4fe33d，沿用上游已整理的公共核心、执行器、图形和平台边界。在 [iOS 总体架构](docs/ios-architecture.md) 用一张图说明完整系统与独立应用的关系，按固件、环境、会话、进程和交互划分成本。保留原版服务策略与进程隔离，把重复准备工作移到合适的生命周期。更新架构总览和入口，修正 Phase 3、4 指向迁移前 IPC 目录的链接。

只读复核第 120–124 轮本地诊断。第 123、124 轮相同构建下，首次接入往返时间相差很大，两轮仍都超时。因此后续按关键服务、应用索引和可见交互的实际进度决定取舍。只改文档，未合并实验分支，未更改运行时或发起新的固件启动。

PowerShell 7 下通过模块边界检查及启动、Phase 5A、系统安装、应用激活和入口等 174 项离线检查。九份文档的 210 处本地链接、30 张表格和代码围栏检查通过，新增 Mermaid 图解析通过。

## 2026-12-29 02:17:50 UTC+08:00 | Phase 5A 同一宿主的低频诊断和验收隔离

为同一宿主增加低频诊断选项 --boot-metrics。通过 Windows 私有环境传递开关，不改变 Apple 作业、权限、启动时钟和窗口策略。记录进程创建、映像首次时钟、已有加载与 CPU 样本、有限清单打开、GPU 探测、面板捕获和退出。按 PID 和映像审计版本整理时序，保留调用跟踪的默认行为。低频记录缺少完整证据，验收器明确拒绝这类记录及未知模式。

隔离实验 129、130 的首份应用清单分别为 150.32、150.29 秒，180 秒内分别 4、9 项，均无可操作画面。第 129 轮 lsd 在 87.346 秒发出图标请求，服务在 98.235 秒签到，98.536 秒收到回复。第 130 轮仅将可靠空队列进入 48 毫秒退避的门槛从 32 降到 4 次，未观察到明确的整机收益，不合入。两轮使用独立探针和实验桥，未作为正式验收。

x64 编译、--check-system 通过，保留既有初始化警告。test_phase5a 74 项、test_boot* 78 项通过。Phase5A 6/6（0ce981ad-463e-45b8-8706-3dfd62d71888）。新增稀疏事件解析测试在该套件后单独随 test_boot* 通过。

## 2026-12-29 02:34:27 UTC+08:00 | Phase 5A 满队列阻塞发送复用就绪事件

第 131 轮各进程末次采样合计约 20.5 万次队列满重试，主要集中在通知和日志消息。第 132、134 轮同一诊断构建在 notifyd 与 logd 均按签名身份匹配后仍有 16.4 万、15.9 万次。第 133 轮将单个待发送目标并入现有就绪快照后降到 5.0 万次。三轮首份应用清单分别在 105.33、87.31、107.17 秒，180 秒内分别 39、53、41 项，均无可操作首帧。覆盖和负载不同，暂只确认减少重复探测。

仅在系统子服务有单个阻塞发送、目标发送权仍匹配并且 IPC 桥明确登记可写事件时退避。保留 24 毫秒重试上限和原请求绝对期限，其他路径继续短轮询。事件触发后按快照重新检查，真正重发仍走原权限与来源核验，私有唤醒不产生客体通知。新增端口销毁测试最初发现唤醒后可能额外等待一轮，已让失效目标在本次调度内走重试并返回错误。第 135 轮验证修正版。

以 x64 构建 trust_ports，在第 132 轮实验桥与原第 113 轮桥分别通过 --service-bootstrap、--boot-statuses、--hybrid-notify，包含真实私有管道满队列、释放、销毁及权利保留。默认 trust_ports 测试也通过。

## 2026-12-29 02:40:28 UTC+08:00 | Phase 5A 通知和日志接收方调度

高并发冷启动时，通知和日志队列已满会阻塞多项互不相关的服务。仅对 D27AP 扩展启动中已完成映像替换、平台签名有效、路径和标识一致且 UID/GID 正确的 notifyd（0）和 logd（272）启用现有提供方调度策略。只调整正常进程类的宿主执行线程，映像结束时恢复，代理及身份不匹配的映像不提升。不调整启动顺序和 IPC 权限。

第 131 轮仅 notifyd 匹配，首份直接子应用清单 132.25 秒、预算内 23 项。第 132、134 轮两者均匹配，同一诊断二进制复测为 105.33 秒和 87.31 秒，39、53 项。第 135 轮叠加发送监听修正为 106.26 秒、46 项。试验使用独立低频构建和备用线程桥，均未形成可操作画面。严守主线程完整服务与原生时钟要求，测量有波动。

新增签名、路径、代理、凭据拒绝测试及线程优先级恢复、工作集策略测试，native-memory.exe 通过。x64 宿主编译和 --check-system 通过，仍有既有初始化警告。第 136 轮使用同时含三次改动的主线宿主与实验桥。

## 2026-12-29 02:46:19 UTC+08:00 | 可选的一次性 IPC 服务线程储备

从第 125 轮候选中提取一次性 IPC 服务线程储备，排除临时管道计时、私有协议及核心改动。第 125、126 轮相同构建的首次管道往返 P95 约为 2.57、277.75 毫秒，首份清单时间 117.05、114.22 秒，不能推定整机必然提速。因此保留默认关闭，宿主环境 IUWP_BOOT_IPC_RESERVE=1 可显式验证。仅在 PID 1 内创建 8 个备用空线程，按原 bootstrap 校验完成后只派发一次，派发失败或无槽位回退原有路径。空闲通道随根任务关闭，不提前授予客体端口或身份。

本地锁定依赖离线 release 构建桥和 phase3-sessiond 通过，IPC 库仍有既有未使用代码警告。Rust 桥 --lib 测试分别在储备关闭和开启时 41/41 通过，覆盖空池、失效槽、一次性派发和根任务清理。第 138 轮计划使用此桥与第 136 轮同一主线宿主，恢复完整跟踪。

## 2026-12-29 03:12:56 UTC+08:00 | 将成功启动的宿主分段耗时纳入低频诊断

第 137、139 轮将 launchd 的长时间 posix_spawn 分解后发现，第 139 轮 291 次成功创建里，标准流复制和独立日志创建累计 25.19 秒，CreateProcessW 累计 63.29 秒。映像读取、策略及签名检查约 0.30 秒，保持原有校验。第 140 轮仅共享诊断输出使前者降低，但进程创建等待上升，故保留独立日志。

仅在 --boot-metrics 下将成功创建的路径打开、映像及策略检查、启动数据准备、标准流、启动配置、Windows 创建和绑定发布七段壁钟微秒附在原有 metric-spawn 行内。先记录时刻再写日志，避免同一事件拆行误配。兼容原有无分段记录，丢弃截断、缺项及负值。保持完整跟踪、客体时钟、启动条件和验收口径。第 138 轮完整跟踪到达目标镜像但未取得首帧或输入响应，第 142 轮隔离试验清单 62 项也未通过验收。预备进程、日志改道、处理器亲和性均为未合并的隔离实验。

x64 构建、24C69 --check-system、test_boot*.py 79 项、Phase5A 6 项、Phase5Infra 8 项通过。构建仍有原有的缺省初始化警告。

## 2026-12-29 03:39:51 UTC+08:00 | 隔离普通服务的模拟调度开销并保留系统工作线程的可用处理器

同一宿主第 143 和 144 轮中，普通模拟线程让出一个逻辑处理器后，Windows 创建 P95 从 819.06 毫秒降至 53.47 毫秒，DLL 装载 P95 从 978.71 毫秒降至 11.68 毫秒，但代理首个采样到换入目标首个采样 P95 从 6.33 秒上升到 11.76 秒。第 146 和 147 轮让代理继续使用全部处理器，再比较已验证的 MobileGestaltHelper。非重叠请求配对中，服务接收前 30 次累计 51.269 秒和 62 次累计 0.077 秒。相同顺序的前 60 份应用清单时间分别为 175.50、128.69 秒。第 147 和 148 轮打开 76 份清单分别在 140.58 和 122.85 秒。不同服务的进度并不齐平，且都没有可操作首帧。

新增显式 --boot-cpu-headroom，保持默认关闭。在扩展 D27AP 启动、无现有进程及线程亲和性限制的八逻辑处理器 x64 上，只在普通直属服务模拟作用域使用处理器 1 至 7。代理、前台、系统建库依赖和 IPC 仍可用所有处理器。MobileGestaltHelper 只在该模式且平台签名、身份、凭据和路径一致时加入现有建库调度。退出作用域恢复原线程掩码。保留服务触发、Windows 进程优先级类和客体进程边界，记录开关请求和实际启用标记。未引入空进程、日志改道或强制等待。

通过 x64 构建、24C69 系统检查、Windows 原生映射及调度作用域测试、test_phase5a 75 项、test_boot* 79 项、Phase5A 6 项和 Phase5Infra 8 项。另已核对 Phase3 的 WSM 27 项、公共 IPC 48 项、桥 41 项和跨运行时 RPC、16 MiB 快照与部分页回复。Phase3 首次遇到依赖准备标记过期，使用脚本核验本地七份归档，重新准备目录并逐字节比较 1461 个文件，仅 .prepared 不同。备份旧标记后采用新标记。主线整机开关对照及 Phase5B 应用回归单独留证。

## 2026-12-29 04:00:51 UTC+08:00 | 对已核验的用户管理服务应用可选启动调度

第 148 和 149 轮用同一诊断二进制、完整作业、新卷、正常时钟对照。lsd 发给 usermanagerd 到接收侧取件的可配对区间合计从约 7.41 秒（10 对）降到 0.002 秒（9 对），不把配对区间当成完整业务时间。相对 launchd 首次时钟，第 76 份直接应用清单从 122.85 秒提前到 102.67 秒。两轮均未证实 180 秒内出现可交互的 Setup。第 150 轮延长观察到 480 秒，340 个 ExtensionKit 清单约在 434 秒才读完。

在显式开启 --boot-cpu-headroom 时，将核验通过的 root 用户管理服务纳入已有索引依赖调度范围。核对平台、签名状态、实际可执行路径、签名标识与 UID/GID，排除代理。保持普通启动、服务权限、生命周期和原版回复。为两项依赖共用正反例，涵盖开关、代理、路径、身份、标识和签名。
x64 构建、24C69 系统检查、native-memory、79 项启动测试、Phase5A 6 项和 Phase5Infra 8 项通过。改动前另用 cedf5de 的默认窗口路径做兼容性检查，Rust 18 项与启动器 26 项通过，计算器输入 3 后等画面超时，未执行文件管理器。该结果不用于启动验收。

## 2026-12-29 04:30:46 UTC+08:00 | 修复 24C69 扩展清单的低频解析遗漏

24C69 把扩展放在 ExtensionKit/Extensions 目录，低频日志已经记到这些打开事件，原解析式只接受 ExtensionKit 直接子项。现在接受两种已知层级，仍按映像版本和路径记录首次有效事件，拒绝其他目录、嵌套插件、错误身份和不完整的行，不改变客体执行。

test_boot_timing 20 项通过。用第 150 轮留存的完整低频记录回放，恢复 76 个直接应用和 340 个扩展。扩展集合与同轮独立 lsd-file 记录完全一致，两路首次采样时间的最大偏差约 0.114 毫秒。该轮为 480 秒诊断，第 153、155 轮直接核对的 180 秒完整跟踪结果不变。

## 2026-12-29 08:52:17 UTC+08:00 | 按映像去重可选的 LaunchServices 清单计时

- 让可选 --boot-metrics 只记录每个 lsd 映像内首次成功打开的目标清单路径。第 150 轮原始 2338 条打开记录中有 416 个不同目标，按原始次数截取前 2048 条会漏掉 48 个扩展。保留首次时钟与 2048 条上限，路径异常或非目标不占额度。
- 不缓存打开结果，每次仍按原路径完成文件操作、权限检查和通知。分配失败只关闭该探针并标记证据不完整，完整跟踪不启用该集合。
- Windows native-memory、24C69 --check-system、80 项 test_boot*.py、Phase5A 六组和 Phase5Infra 八组均通过。第 160、161 轮使用此前的二进制，均未观察到原版 Setup 响应输入。此改动只影响诊断。

## 2026-12-29 09:09:41 UTC+08:00 | 减少 x64 执行 ARM 辅助函数的调用开销

- 第 154 轮宿主采样在 ARM 地址模式辅助函数中看到重复执行开销。只对 x64 构建的 qemu/target/arm/helper.c 提高 LLVM 内联阈值到 1200，限制代码体积影响。原有指令语义、权限、异常与调度不变，脚本哈希自动使旧库构建缓存失效。
- 24C69、全量服务、正常时钟、断网、新卷、192 槽、CPU 预留与 IPC 备用线程开启。两组完整跟踪按不同顺序运行。原版第 161 轮与内联第 160 轮打开相同顺序的 76 份应用清单约 112.44 和 107.11 秒。88cf687 上复测第 163 与 164 轮约 113.52 和 102.17 秒。后组最近采样点 lsd 宿主进程 CPU 44.27 和 39.55 秒，周期 156.25 和 140.41 十亿，私有工作集 169.38 和 169.44 MiB。163 轮在该点有 259 次硬缺页，164 轮为零。采样时间、并发和缺页有差异，不能将全部差额归因于内联。两轮均未见扩展清单或可操作首帧。
- Windows x64 重新构建，预算与 PC、14000 项比较分支、共享 TLB、访存保护与异步退出测试通过。24C69 --check-system、test_boot*.py 80 项、Phase5A 六组、Phase5Infra 八组均通过。第 162 轮中断不计，第 164 轮采集结束后计时整理中断，已从同轮原始日志重建。详见本地 build/p0-morning/report.md。

## 2026-12-29 09:38:30 UTC+08:00 | 关联接收等待与同一端点上的握手超时

- 离线 boot_ipc_waits 保留没有配对发送的接收等待中的远端端口。当本映像、监听端口、最新绑定、接收端点和等待前最后一次 52 字节握手都匹配，且发送超时，在 otherWaits 标出 timedOutHandshakeLine。后续重试、端点或监听者重绑定、线程恢复和 exec 均不沿用旧关联。不新增已发送的业务请求，不改运行时或权限路径。
- 对照第 165 轮 profiled PID 164 的 7054 行与 7039 行，第 167 轮 PID 152 的 11575 行与 11566 行，均是线程 2 在接收端点 7303 等待。此前的 com.apple.tccd 查找属于上下文，不能据此认定它导致其他线程不回复。
- 启动相关 Python 测试 81 项通过，包含监听端口与端点复用、其他映像、成功重试和恢复的负例。通过 git diff --check。

## 2026-12-29 09:41:40 UTC+08:00 | 记录完整冷启动的建库、锁等待与首次设置回复链

- 更新 docs/phase5a-ios-status.md。区分 180 秒完整跟踪、隔离构建和 720 秒长测。第 166 轮同轮记录锁持有者端口与等待映射的工作线程相符。第 165、167 轮均记录应用数据库的实际回复、SpringBoard 主线程恢复以及原版 Setup 启动，均未观察到有效窗口首帧或交互。
- 第 167 轮使用第 165 轮宿主和桥，独立采集脚本启用详细交付日志。完整回放两轮 boot_ipc_waits.py，核实 532 字节请求在第 167 轮被交付给 profiled，回复权 9f03 未观察到发送。两轮各 20 次 tccd 因配置加载失败退出。保留跨线程因果关系未证实的限制。核验两轮验收文件、主程序及桥哈希、服务映像数量、启动条件，git diff --check 通过。

## 2026-12-29 10:02:01 UTC+08:00 | 合并启动端口和通知订阅的有序遍历

- 对共享端口的常规批量快照，同步遍历按任务本地名称排序的端口表和通知订阅表。按批保存 SEND_POSSIBLE 的待通知状态，发出整批通知后从后继名称重新定位，避免继续使用已擦除的迭代器。接收端不再额外查一次通知表。保留所有 WSM 权利查询、单端口路径、旧桥回退、唤醒与超时条件。
- trust_ports 增加跨 256 项边界的真实桥接用例。258 个接收权转移后，257 个发送可用通知各送达一次，保留的死亡订阅在对象销毁后得到对应通知，第二轮无重复。x64 默认用例、--service-bootstrap、--boot-statuses、--hybrid-notify 均通过。
- 独立同进程交替调用旧、新 pollShared，固定稠密订阅和实际本地桥，各取五次均值的中位数。1024 个端口每扫 96.88 降到 66.48 微秒，2640 个从 299.57 降到 201.07 微秒。第 168、169 轮带相同字段计数，launchd 平均每扫 640–767 项时，扣除桥调用后的每项墙钟中位数 175.49、168.87 纳秒。仅据此保留局部降耗。第 169 轮早期有短暂宿主文件搜索。两轮 76 份应用清单约 101.72、102.11 秒，180 秒内扩展 12、6 份，均无可操作画面，未证实整机提速。

## 2026-12-29 10:46:57 UTC+08:00 | 按同等清单工作量复核 x64 ARM 辅助函数内联

- 第 170 轮在 lsd 执行线程的 7,377 个本机样本里，pauth_auth 与 pauth_addpac 合计 1,371 个。只对 x64 的 qemu/target/arm/helper.c 将内联阈值从 1200 提至 2800，不涉及客体指令语义、校验、异常、计时或调度。该单元代码段由 141,392 增到 179,520 字节。
- 两组 24C69 全服务手动冷启动均为新卷、正常时钟、断网、192 槽、390×844@3，预留一个逻辑处理器，启用 IPC 备用线程。按首个应用至第 76 份不同应用之间的 350 条成功清单记录校验逐路径次数。取前后时钟中点并线性插值邻近宿主样本。原设置第 172 轮与调整第 171 轮 CPU 26.54→25.43 秒，周期 93.87→89.39 十亿，墙钟 39.54→36.82 秒。1aae28b 反序验证第 177→178 轮，CPU 26.23→25.70 秒，周期 92.51→89.75 十亿，墙钟 39.70→41.68 秒，局部顺序有差异。两组 180 秒内扩展分别为 0→18 与 5→11，均无可操作首帧。只确认局部 CPU 降低，整机未达标。
- 正式重建与实验库该对象的代码段重定位位置相同，重定位之外的字节一致。执行器预算、比较指令、共享 TLB、存储退出、24C69 系统检查、81 项启动单测、Phase5A 六组、Phase5Infra 八组通过。物理核预留和两项进程批量等待未证明整机收益，均留在隔离目录。

## 2026-12-29 11:00:54 UTC+08:00 | Phase 5A 第 181 轮索引与 Setup 生命周期

同步完整保留苹果系统行为的 P0 验收要求，补录 168–181 轮的取舍与对照。第 181 轮按 167 轮条件启用详细 IPC，720 秒诊断仍未见首帧。对齐 3,011 次同序清单、宿主 CPU、调度区间与各映像的时钟。核实 profiled 于 595.57 秒交付请求，600.23 秒 RunningBoard 成功终止 Setup，之后才销毁接收端口。两次权限握手超时和工作线程未直接回复的因果尚未证实。复核 boot_acceptance、boot_ipc_waits 及跨进程生命周期，保留超时结论。

## 2026-12-29 11:13:51 UTC+08:00 | 区分启动超时、接收端口和回复权证据

第 181 轮存在 profiled 交付请求后销毁接收端口、RunningBoard 成功终止 Setup 和稍后失败的重试。为避免把它们都解释成同一种未回复，boot_ipc_waits 单列成功的 terminate_with_payload 调用，只按目标 PID 提示，不推定退出和跨日志顺序。对唯一交付事件仅引用同一映像、同一接收名称、交付之后的首条成功 destruct，独立保留翻译后的回复权发送观测和原等待状态。端口名有复用可能。未改动宿主运行路径和权限逻辑。
验证 21 项 IPC 等待分析单测通过，覆盖早于交付、错误名称、失败返回、跨版本复用及终止失败。重新读取第 181 轮三份原始日志，识别 PID 22 第 139381 行目标 713、代码 8badf00d 与 PID 150 版本 276 第 7489 行接收名 a003 销毁。未观察到首帧，目标仍在执行。

## 2026-12-29 12:33:11 UTC+08:00 | Phase 5A · 核对容器发布的实际完成量与失败路径

- 为了核对每轮容器初始化是否完成等量工作，boot_timing.py 离线按已核对的 containermanagerd 映像、PID、执行版本和 Data 或 Shared 目标类别，统计从 Staging 移入的成功数、失败数、十进制 errno 和首个失败行。仅解析完整的 rename[128] 记录，不保存 UUID，不增加客体热路径负担。没有跟踪记录时不输出该项。
- 第 187、188 轮用相同隔离构建、新卷和 330 秒诊断预算，均未出现首帧或交互。第 187 轮的写锁优先级开关未传入服务子进程，未将它作为有效提速试验。扩展观察数 143、174，前 140 个扩展的成功清单打开为 833、823，不能等量比较。框架段两轮均 623 次同序成功打开，墙钟为 67.107、64.233 秒，lsd CPU 为 60.279、58.514 秒。
- 83 项 test_boot*.py 通过。用当前解析器回放第 185 至 188 轮容器进程原日志，前两轮未见失败，第 187 轮 Shared/AppGroup 失败 1 次，第 188 轮 Data/Application 失败 1 次、Data/PluginKitPlugin 失败 7 次，均为 EACCES。第 188 轮 workers/69.stderr.log 首次失败在 15025 和 70734 行。不能从这一错误值判定 NT 失败步骤或权限来源，继续分步定位。原始记录和比较在 build/p0-morning/current188.log、paired140.log 与 report.md。

## 2026-12-29 12:42:37 UTC+08:00 | P0 Mach IPC · 复用私有管道的重复轮询请求编码

- 私有管道只保留上一组 BootPoll 请求的端口与字段序列和编码。发送端收到相同输入时复用完整帧，服务端要求载荷逐字节一致才复用已解码的输入。每次请求仍实际过管道，内核每次重新检查任务与权利、队列深度、发送可用性和一次性唤醒注册。普通 IPC、审计、撤销前后检查、旧帧格式和断线处理保持不变。无效计数和超长载荷不加入服务端缓存。
- 动机是每次扫描都在分配两份数组并对相同端口反复执行 JSON 编解码。代价是每个活跃管道端多保留一组有界的查询内容。验证了线格式逐字节一致、重复及改变字段、顺序、分片、2048 端口、混入其他 RPC、损坏输入、消息到达和出队、权利消失与事件触发后再次登记。
- 在 Windows x64 Rust 1.100.0 上，离线锁版本 Release 核心 50 项、桥接 42 项测试通过。日志在 build/p0-ipc-next/core.log 与 bridge.log。尚待交替私有管道基准和整机对照，不据此宣称端到端提速。第 189、190 轮保持旧桥以单独核对文件元数据写锁。

## 2026-12-29 13:00:41 UTC+08:00 | 性能分支 · 分开核对宿主时限与指令预算

- 按用户要求从 1ee1fe3 建立 perf/phase5a-host 和独立工作树 iUWP-perf。此线负责性能，TCC、Sandbox 和向导功能修复由另一工作树负责。固件、构建工具和历史证据可读复用，后续性能源码与提交独立。保持正常时钟、完整服务、逐轮新卷、同一组 192 槽和真实输入验收要求。
- 核对 DLL 实验时发现原版与候选的窗口和命令行超时测试均把真实时间截止当作指令预算耗尽。引擎分别报 execution deadline 和 execution budget。将时间测试的指令限额明确设到不会先触发的值，严格区分两种报错，保留退出码 125、短指令限额和精确边界测试。未修改宿主或客体的默认计时与退出路径。
- 两个隔离宿主各先复现 2 项断言失败，修正后各通过窗口生命周期、执行限制与访存异常 3 项。原始记录在性能工作树 build/validation/before-* 与 after-*。

## 2026-12-29 13:00:46 UTC+08:00 | P0-5 · 24C69 tccd 内建 Sandbox 配置与 profiled 回复核对

- 核对第 167、181 轮工作进程及 launchd 原始日志。两轮在 Setup 启动前各有 19 次 tccd 因配置缺失退出，采集结束前各有第 20 次。对照本机 D27AP 内核缓存与 libsandbox.1，0x16 只探测名称，随后由选择器 1 安装。系统卷上缺少的 .sb 文件属于回退路径。
- 仅为匹配 24C69 信任缓存、签名标识、CDHash、可执行路径、父进程、移动账户和已验证 TCC 存储授权的原版服务实现这两个调用。探测不改权限，安装拒绝附加参数、重复安装及遗留的数据卷文件句柄。限制数据卷访问到 TCC 和两个临时目录，保留祖先元数据查询与原有文件权限，限制文件导入、联网、派生及换入进程。这是该版本的受限实现，未实现通用 Seatbelt 解释器，权限决策仍由客体执行。
- 启动报告按作业和 PID 单列 Sandbox 退出。离线 IPC 分析区分收到请求、销毁接收名称和释放翻译后的回复名称，按映像及交付顺序关联。x64 构建、系统根检查、签名与 VFS 正反例、普通应用 filepolicy、3 项 Runtime、76 项 Phase 5A 与 84 项启动测试通过。
- 独立使用 build/p05-tcc 下的宿主 a4f5bd073263 和第 181 轮的桥 b48c7b58a668，保持 724 个作业、新卷、正常时钟、手动、断网和原版看门狗。boot1（192 槽、720 秒）与 boot2（224 槽、1050 秒）均只启动一次 tccd，无 Sandbox 退出。两次 profiled 均向 tccd 发出 176 字节请求并收到 44 字节回复，线程 2 恢复。boot1 停机后数据库及 WAL 副本通过 SQLite quick_check。没有改动性能线或项目启动默认值。
- boot1 在 718.65 秒因子进程表满而无法创建 Setup。boot2 未见表满，Setup 790 发出 532 字节请求，profiled 157 在 956.91–956.95 秒获得回复权 d303。966.34 秒 RunningBoard 终止 Setup，之后才销毁接收端口 d103 并释放 d303。未观察到直接回复。同期配置文件写入及 fsync 处于跨越看门狗的采样区间，无法单凭相邻时钟确定耗时归属。两轮均超时 125，无首帧、输入或交互验收。详见 docs/phase5a-d1-tccd-audit.md。

## 2026-12-29 13:02:57 UTC+08:00 | 降低高并发启动时的子进程查找开销

- 本分支只做性能。保持 Apple 行为、权限、身份、隔离、时序和异常路径，功能修复由独立分支处理。按真实交互和等量工作验收。
- 同一父进程的子表按 PID 递增追加，回收只删除，exec 只改审计代次。32 项起在原表内做有序查找，小表保留线性查找。未改容量、退出检查、句柄持有与回收时机。测试覆盖空表、稀疏 PID、首中尾删除、边界和 const 查找。
- 逐文件核对编译副本相同，codesign.exe signed-probe 通过。9 组静态查询微测的顺序查找中位线程周期，191 项 209.76 → 48.02，32 项 53.01 → 30.15。小表有分支成本，8 项 44.59 → 47.75。运行中整机收益另测，不据此调整槽数或判定启动达标。
- 补记 1ee1fe3 的私有管道实测。无并发编译时 6 组 AB/BA，同一 128 端口快照中位每次 69.41 → 49.87 微秒，逐次变化时 72.99 → 68.60 微秒。仍逐次检查真实状态。证据保存在原实验目录 build/p0-slot-next/hybrid-quiet.csv 和 build/p0-ipc-next/table.log。

## 2026-12-29 13:05:11 UTC+08:00 | 合并 P0-5 tccd 修复到 main

- 合入 fix/phase5a-tccd 的 7fd4f90，保留独立合并记录。仅包含 24C69 tccd 配置与访问限制、启动及 IPC 诊断、测试和文档。性能优化分支继续独立验证。
- 核对合并结果与修复分支一致，复跑 84 项启动测试和 76 项 Phase 5A 测试均通过。Setup 的 532 字节请求仍未观察到直接回复，保留交互验收未通过的结论。

## 2026-12-29 13:25:20 UTC+08:00 | ARM 执行缓存先验证撤权失效，保护真实取指语义

- 继续 P0 性能分支。强化 ARM 间接分支测试时，在未显式删块、仅将可执行映射改为只读的情况下，原版、直接慢路和双槽候选均错误返回成功，预期为 UC_ERR_FETCH_PROT。定位到 uc_mem_protect 只处理当前 PC 落在范围内的退出，无法覆盖下一次经另一入口取指。
- 在已验证的 x64 构建上，仅对失去执行权的 RAM 映射，在权限改变前按拆分后的 addr、len 调用引擎既有失效接口。保留当前 PC 停机、翻译器和权限判断。将补丁加入构建摘要和原有的临时索引流程。Windows ARM64 后端没有改动。
- 新增间接分支回归，覆盖自然相邻槽、冲突、4/16 KiB 页末跳转、仅目标页身份变化、执行撤销和恢复、解除映射、重映射、全表清空与诊断计数。接入 x64 原生 -Test。
- 复核基线 70 个 COFF 成员仅 uc.c.o 改变。与正式补丁同哈希的隔离库通过上述用例以及指令预算、14,000 个比较、同步停止、内存保护与 TLB 测试。仅本次对照构建通过，后续 ARM 性能对照两侧都必须带该修正。
- 第 189/190 轮是另一个隔离 VFS 写锁调度对照。开与关两轮同一程序、724 项服务，无交互。慢样本累计持久化锁等待 10.037/80.143 秒，但元数据锁获取失败 261/246 次。框架段同序 623 次打开，72.834/73.211 秒。两轮各 4 次宿主改名提交失败，涉及不同清单，扩展 1→132 的打开数 785/779。暂不合入写锁提权。以上墙钟相对 launchd 首次计时，非 Windows 请求到交互的验收。

## 2026-12-29 13:53:15 UTC+08:00 | VFS 复用单次路径解析缓冲区，保留相对打开和权限检查

- P0 VFS 的第 191（开）/192（关）轮使用同一二进制、两张新卷，比较按文件身份和写入代次验证的目录所有者缓存。两轮 724 项、同序 350 次应用与 1,355 次扩展打开、同量 623 次框架打开，未记录容器改名失败。前 227 个扩展的扫描段为 146.471/150.694 秒，但启用缓存时到达第 227 个扩展反而晚 8.925 秒，元数据锁失败 226/137 次。第 191 轮开头约 11 秒与引擎测试收尾重叠，不能定量归因。该候选即使在采样中有约 85% 命中仍不默认启用，补丁保存在本地 build/p0/cache3.patch。
- 采用生命周期更短的路径复用。每个中间组件直接在 UTF-16 栈缓冲区上做场景名处理，并交给同步的 mutations::open 执行组件合法性和设备名检查。只为最终叶保留独立字符串。设备名按首个点与尾部 ASCII 空格得到 stem，仅对可能命中的长度执行最多 7 个代码单元的 ASCII 大小写转换。不保留跨调用路径或权限结果，继续对每级执行相对打开、句柄检查、凭据与 ACL 校验并钉住祖先。
- 目录操作回归通过。覆盖超长设备名、大小写、上标数字、空白、无效祖先、Unicode 叶名和场景子目录。正式文件与通过测试的构建副本逐字核对。
- 取 50 个既有路径、163 个组件与 28 个边界样例做 6 组交替局部测试，每组输出一致。纯组件处理平均每路径线程周期 2919.52 → 1299.72、墙钟 815.51 → 362.66 纳秒，周期 6/6 下降。此项不含 NT I/O。第 195 轮再与第 194 轮核对系统进度。
- 第 193/194 轮 ARM 双槽与基线均含 c0a32e9。第 21→201 个扩展同序 1,081 次清单打开，墙钟 119.371/121.646 秒，lsd CPU 72.993/72.000 秒，容器服务 CPU 36.544/37.467 秒。混合分支测试也未稳定减少执行周期。保留回归与撤权修正，双槽仅留在实验目录。两轮均无可交互首帧。

## 2026-12-29 14:14:39 UTC+08:00 | 按四组整机对照撤回 VFS 组合改动，保留回归

- 补齐 194→197 四种组合。新 IPC 配原路径、配新路径、旧 IPC 配新路径、配原路径。第 194/197 轮宿主 8b3f860a3535，第 195/196 轮 18191222721e，桥分别为新 19a67a5abcd8 与旧 e86c26c35f38。四轮全新手动卷，724 项、192 槽、断网、正常时钟。无目录提交失败，未得到可交互画面。
- 以 launchd 首次时钟为零点，分别在 168.542/165.126/191.175/187.045 秒进入首个扩展，在 297.810/304.175/329.478/326.639 秒读到第 193 个扩展。195 比 194 在同序 1,151 次打开下晚 6.365 秒。196 比 197 少一次成功打开仍晚 2.839 秒。对四轮均同序的八段独立比较，VFS 对墙钟的方向不一致，lsd 与容器服务的平均 CPU 时间均上升。各配置只跑一轮，不能确定因果。
- 不因微测改善就默认启用。还原 4b05f0a 的 mutations.hpp，保留新增的目录测试，并重新编译验证通过。候选保存在该提交和 build/p0/path3.patch。IPC 版本在两组都更早到达第 193 个扩展，结合独立管道测试保留。不能将全部时间差归给 IPC。保留单轮日志、全部区间和排除依据，见 build/p0/pair-194-195-196-197.json 和 factor-summary.log。

## 2026-12-29 14:30:01 UTC+08:00 | P0 ARM 跨页撤权覆盖 4 KiB 与 16 KiB 的连续和分离映射

- 补齐 c0a32e9 的执行权限回归。对 4 KiB 与 16 KiB 页，分别以独立映射和一块连续两页的映射预热间接跳转，只撤销目标页执行权，验证源页仍可跳转、PC 在目标页首地址、返回 FETCH_PROT 且 X0 未被写回。恢复权限后再验证指令写回、缓存失效、解绑与重映射。
- 使用第 198 轮对应的正式 x64 引擎库 924CCCBD3F47 编译，四种映射组合及原有分发测试全部通过。仅扩展测试，未改变该轮的受测程序、引擎或客体行为。

## 2026-12-29 14:31:40 UTC+08:00 | P0 第 198 轮正式验收与 194 至 197 轮服务端对照

- 性能分支继续只做 P0。第 198 轮按 07aa584 正式重建，24C69 手动新卷，正常时钟，724 项服务，未启用额外 IPC、ARM 和宿主采样。Python 158、Rust 50+42、5 组引擎测试、24C69 检查通过。600 秒观察后仍无可见首帧、输入及客体响应，180 秒未达标。未将进程出现或局部降耗作为验收，不改功能分支。
- 与 167、181 轮逐条核对首个应用到主库打开的 3,011 次清单，三轮顺序完全一致。第 198 轮相对 launchd 首时钟，应用 76 在 100.636 秒，扩展 1/340 在 172.098/407.056 秒，主库打开 409.091 秒，匹配回复后 SpringBoard 恢复 409.409 秒，Setup 首次时钟 532.399 秒，runningboardd 约 557.678 秒对该 PID 的终止调用返回成功。
- 四轮共 4,320 个配对请求中，44 个与同一进程的慢持久化记录重合。重叠时间不能直接算作请求阻塞。保留写入顺序和持久化语义。记录对照限制、回归、构建指纹和本地复核文件，报告见 docs/phase5a-p0-performance.md。

## 2026-12-29 14:33:22 UTC+08:00 | 补录第 198 轮同步请求送达与终止时序

- 用仓库 boot_ipc_waits.py 复核第 198 轮成功发送的 532 字节请求。Setup 664 主线程等待 2303，profiled 130 在 541.327–541.356 秒收到，约 557.678 秒 runningboardd 对 664 的终止调用成功，之后才观察到接收端 a003 销毁。没有可核验的直接回复。正式日志不能确认回复权的后续归属或 16.23 秒采样空白的原因。
- 在 P0 报告中区分送达和回复，避免把耗时归给未证实的传输阻塞。仅补充性能证据，不介入另一分支的功能修复。

## 2026-12-29 14:58:27 UTC+08:00 | P0 按 Darwin 属性请求省去不使用的固件执行位探测

- P0 VFS 只在 getattrlist 和 getattrlistbulk 的常规记录不请求 mode 和 userAccess 时跳过只读固件的 Mach-O 执行位推断。默认 stat、授权和执行路径仍按原方式探测，继续逐级打开、验证句柄及查询 Basic/Standard/Id，数据卷所有者、ACL、错误返回全部保留。没有缓存权限或改变服务调度。
- 新增真实 Process 系统调用回归，测试可执行 Mach-O、普通文件、目录、不存在路径、单独与组合权限字段、重复类型查询和批量返回。独立工作副本的完整 native_memory 通过，本次源码与受测副本逐文件核对一致。
- 第 198 轮 lsd 的 25,249 次只读路径请求在真实固件上重放 12 遍。每遍全部成功，Windows 读取 3,664→1,217 次，线程周期中位 102.23→91.79 亿，墙钟中位 2.870→2.570 秒。Windows 访问时间在相同实现的两遍间也变化。记录所有动态 atime 差异后，其余投影字段和返回码一致。未修改时间戳或时钟。
- 第 199/200 轮同诊断宿主 9081423a336b，单一开关关/开，724 项服务、正常时钟、断网、新卷，均未通过交互验收。原日志中 5 个条目被 BootPoll 插入行拆开，保留行号复核后，扩展 1→196 两轮都是 1,169 次打开、12,645 次固件属性查询。第 1→21 个扩展打开顺序有差异。其余九段逐条同序，合计墙钟 126.322→120.861 秒，lsd CPU 75.166→73.651 秒，内核 CPU 10.272→9.178 秒。全程到达扩展 196 为 328.942→316.266 秒，内存及并发负载不同，不将全部差额归于该改动。保留的依据为同请求 I/O 减少、回归通过和整机对照。实测脚本、完整区间、修正行号均在 build/p0/attributes。

## 2026-12-29 15:16:36 UTC+08:00 | 第 201 轮 P0 正式复测与 Setup 末段时序

- 补录 199–201 轮、新的 VFS 回放及两组 ARM 入口候选。第 201 轮按 1f13b64 重建正式宿主，IPC、sessiond、ARM 库与第 198 轮一致。两轮 3,011 份清单打开、25,089 次固件属性查询各自逐条同序。扩展扫描 234.958→222.711 秒，但开始晚约 10.792 秒，180 秒进度由 12 个扩展回退到 0 个。主库只早约 1.285 秒，Setup 首时钟只早约 2.129 秒。没有首帧、输入与响应。
- 第 201 轮 Setup 访问 profiled.public，收到 10 个 96 字节回复。没有重现第 198 轮的 532 字节请求。GPU 表面绑定后约 5.4 秒内，大量时钟读取与 logd 消息交替，未证实服务端阻塞。563.051 秒 runningboardd 对 PID 664 的终止调用成功。未改动独立功能分支。
- 18 组与 24 组 ARM 对照中，短条件分支收益没有稳定覆盖直接跳转，均保留在隔离目录。见 docs/phase5a-p0-performance.md。

## 2026-12-29 15:23:26 UTC+08:00 | P0 Mach 接收按会话复用已初始化的暂存区

- 第 201 轮工作进程日志中，119,263 条成功接收记录有 117,114 条不超过 1 KiB。原队列每次先将 64 KiB 清零再移交整个向量。仅在向本地队列取包时按 SessionIpc 惰性保留初始化过的接收区，对小包只复制桥确认有效的前缀。32 KiB 起移交原缓冲。每个实际接收的会话最多额外保留一个 64 KiB 接收区，192 个这样的会话约 12 MiB，未计分配器。
- 小包复制分配失败时仍交付已确认的原向量，不重新收包。原 poll 的调用者容量、内核收发、审计、辅助数据、唤醒和权限处理保持原样。桥接用例最初的辅助头格式无效，修正了测试输入，未修改内核校验。显式运行 trust_ports 默认、--boot-statuses、--service-bootstrap、--hybrid-notify 均通过，包括本地与私有管道 24 至 65536 字节、满辅助数据到空、超时、短缓冲重试、身份和权利转移。build/p0/receive/oom.log 的独立定向分配失败测试通过。
- build/p0/receive/bench.csv 与 summary.log 为最终代码，同一进程内每种大小 12 对交替真实收发。128 字节本地中位数 5.83→3.27 微秒，私有管道 124.38→123.22 微秒，发起线程周期分别降低 42.57% 和 5.27%。52 字节管道墙钟 114.66→116.27 微秒，周期下降 2.48%。32 KiB 本地墙钟回退 7.74%。保留短包优化进入第 202 轮，微测不能推断冷启动通过。

## 2026-12-29 15:44:37 UTC+08:00 | P0 复核第 202 轮并复用私有管道完全相同的状态回复解码

- 第 202 轮 724 服务、正常时钟、新卷手动冷启动仍未通过。相对第 201 轮主库 407.807→410.627 秒，Setup 首时钟 530.270→519.398 秒。清单仅相邻两个交换，其余工作量及 profiled 收件、终止证据见 docs/phase5a-p0-performance.md。32 位 ARM 存储退出检查在虚拟 TLB 下不稳定，未采用。
- 私有管道每次都取完整的新消息。仅在当前回复内容与此管道最近解出的状态帧逐字节相同时，复用该帧的解码结果并归还独立的行向量。每次内核评估、权限、唤醒登记、撤销、结果行数检查与错误处理不变。只保存不超过 65,536 字节且有 1 至 2,048 行的状态帧，其他回复按原路径解码。没有合入服务端编码复用，它在 512 端口逐次变化时六组周期全部增加。
- 隔离构建 51 项内核、42 项桥接测试通过。新用例覆盖改变一行、顺序与长度，返回值独立，截断、错误、空、超界和过长帧。build/p0/poll-read/summary.log 为 6 对交替的实际管道请求。重复 128/512 端口时，配对时间比中位数 0.8474/0.8681，周期比 0.8476/0.8701。512 端口每轮结果变化时周期比 1.0257，每 16 次变化时为 0.8721。仅让客户端改动进入第 203 轮，整机仍须单独验收。

## 2026-12-29 15:59:00 UTC+08:00 | P0 ARM 首写仅遍历已填充的地址转换模式

- 第 203 轮使用与第 202 轮相同的宿主、引擎和新卷手动配置，切换 4225bfb 的 IPC 组件。3,011 条清单的路径及频数相同，25,089 条成功属性查询同序。首扩展 180.412→175.189 秒，主库 410.627→406.058 秒，Setup 首时钟 519.398→503.482 秒。原版 Setup 发出的 532 字节请求约 511.749 秒送到 profiled，未见相应接收，约 527.307 秒收到看门狗终止调用，未过验收。单轮差异不能证明因果。
- 在 x64 的 shared-tlb 补丁内，首次可直接写入时使用 c.dirty 位图枚举活跃地址转换模式。填表前置位，整模式刷新时同时清空主表和受害者缓存。仍对每个活跃模式检查对应主槽和 8 个备用槽，保留精确地址和标志比较及全部快照、权限、写钩子和执行代码失效条件。单模式由 108 个槽缩至 9 个。未改客体时钟与指令预算。
- 增加虚拟 TLB 同槽写、刷新、物理只读、未映射、重新映射和旁页隔离测试。新旧引擎均通过。build/p0/dirty/d01 为仅替换 cputlb.c 的隔离构建，16 KiB 虚拟页下 10 对测试保持回填数、块数、指令数与轮询次数一致。512/8192 页首写配对周期比中位数 0.8376/0.7570，循环 512 页命中场景 1.0034，循环 8192 页 0.8116。纯读对照亦有波动，不外推整机百分比。完整构建和第 204 轮保持 IPC 不动。

## 2026-12-29 16:14:57 UTC+08:00 | P0 第 203 与 204 轮冷启动验收和同条件对照

- 第 204 轮完整手动冷启动在 600 秒预算后以 125 退出。Windows 请求到真实绘制、输入与响应无有效时间，不能把相对 launchd 的 482.237 秒 Setup 首时钟视为验收。主库 381.412 秒，SpringBoard 恢复 381.626 秒，Setup 发出 532 字节请求并被 profiled 收取，未见匹配的接收。看门狗终止调用约 505.141 秒成功。
- 将第 201–204 轮工作量、相对时刻、管道与 ARM 单变量对照和失败路径写入 docs/phase5a-p0-performance.md 及本地 build/p0/report.md。203→204 主库早 24.65 秒、Setup 首时钟早 21.25 秒。单轮差异不作因果判断。保留每轮独立验收，未改功能分支。更正编译日志计数，两个编译输出合计 imeCaret 4 次、candidate 1 次。
- 本次工作限定在 P0 性能。后续以同等工作量的扩展注册、框架 CPU、SpringBoard 恢复后约 101 秒的依赖链为重点，保持完整行为、权限、异常路径和正常时序。TCC/功能分支保持独立，180 秒可操作目标继续有效。

## 2026-12-29 16:38:03 UTC+08:00 | P0 · 针对重复大批 Mach 端口查询复用名称排列

- 在 perf/phase5a-host 独立推进 P0。第 205 轮隔离诊断每 256 次合格查询抽样一次，比较同一锁内两种读取取到的权利引用。3,552 批共 1,046,813 项无差异，launchd 的 542 个至少 512 项样本中有 537 个与此前一个合格批次同名同序。没有改变服务策略或接入 tccd 功能分支。
- 在原校验和快照锁下，仅对至少 128 项且空间大小不超过请求两倍的任务按需保留一批名称和排列。换名或稀疏仍逐项取权，重复时顺序遍历当前名字空间。按原顺序检查队列、发送权限、无发送者和唤醒注册，不跨请求保留权利、结果或对象引用。任务结束释放数组。
- 新增 256/1024/2048 项与 17 项小批对照，覆盖重复名、无效名、动态撤权、同名重建和唤醒注册接近上限时的顺序。隔离版 IPC 52/52、桥 42/42 通过。8 对交替微测，512/1024/2048 项重复查询线程周期比 0.481/0.283/0.274，32 项重复查询为 1.125，换名和稀疏条件也有回退。未选择扩大到小批、拆循环或双版本编译。以第 206 轮同条件冷启动复核取舍。证据位于 build/p0/post/bench-boxed.log、build/p0-host/run205/shape.csv 和 build/p0/post/。

## 2026-12-29 16:52:05 UTC+08:00 | P0 · 撤回未能改善整轮进度的 Mach 名称排列试验

- 第 206 轮正式 158 项 Python、52 项 IPC 和 42 项桥测试、三个 trust_ports 模式及固件检查通过。与第 204 轮同宿主、同 ARM 引擎、同一服务配置，均为独立新卷。建库前成功打开 Info.plist 各 3,011 次，顺序有变但多重集一致，25,089 次元数据查询顺序一致。
- 固定前 150,016 次 launchd 扫描，首批累计 22.240 → 18.846 秒，检查项数约少 0.81%。SpringBoard 同口径 25.094 → 25.280 秒，前台进程前 5,504 次扫描首批累计 0.600 → 0.704 秒。180 秒扩展数 18 → 13，主库 381.412 → 394.527 秒，Setup 首时钟 482.237 → 510.978 秒，均未见真实输入和客体响应。不能单凭一对整机数据认定因果。
- 结合短批和稀疏微测回退，撤回 6a12bcd 的实现与专属夹具，保留其历史提交、隔离测试和原始证据。IPC 代码已与 0f80700 相同。下一轮使用第 204 轮原件做新卷复核。第 206 轮审计、工作量、固定批次结果分别在 build/p0/post/audit206.log、pair206.log、polls206.log。

## 2026-12-29 17:05:25 UTC+08:00 | P0 · 向已订阅的父进程交付真实镜像换入事件

- 沿 P0 的 launchd 启动链排查。第 204 轮 PID 198、551 的 EVFILT_PROC 组合订阅都早于镜像实际换入，但原逻辑只上报退出，launchd 随后把两次退出均记作代理启动失败。第 207 轮回到第 204 轮二进制，主库 573.897 秒才打开，采集超时。该轮波动不支持由单次冷启动估算 IPC 收益。
- 仅在子进程成功切换镜像并更新引导身份后发布换像版本。复用原进程状态检查，每个订阅独立保留观察边界，换 UID/GID 不触发换像，晚订阅不重放，wait4 先收割时保留最后换像及真实退出状态。进程标识和访问限制沿用原规则，不增加轮询频率，不向同级进程暴露换像事件。仍要求组合订阅含 NOTE_EXIT，未合成 NOTE_FORK。父子进程应使用同一个版本的私有共享结构。
- 对比实际应用的 6 处文件与隔离编译源码逐一一致。Windows codesign 及独立工作队列事件测试通过。使用第 204 轮 IPC、引擎和新宿主运行 10 项真实 ARM 客体回归，通过 execve、POSIX_SPAWN_SETEXEC、失败换像、签名验证、收割后事件、bootstrap 继承等场景，固件检查通过。证据在 build/p0/note-exec/t-11a59128c9 与 g01/guest.log。整机启动和服务退出影响留待第 208 轮实测，未修改 tccd。

## 2026-12-29 17:20:57 UTC+08:00 | P0 · 核对进程事件、同条件启动波动及 ARM 反例

- 更新 docs/phase5a-p0-performance.md 与本地 build/p0/report.md，列出第 205–208 轮各阶段、诊断边界、负载、控制版本及真实验收。第 208 轮 600 秒期限内仅到扩展 135，无可操作首帧。两个约三秒的窗口中 iuwp.exe 只获得约 3.40 和 2.28 核，不能外推整轮。
- 第 204、206、207 轮分别与 208 按相同服务、镜像、退出原因及组内次序匹配，每次得到 14 项服务的 37 对退出，错误换像失败警告均从 26 次变成 0。保留 0c22dce 的语义修复，尚未证明启动更快或重启减少。没有改动另一分支的 TCC。
- ARM TBZ/TBNZ 高位符号比较方案在 4/16 KiB 虚拟 TLB 功能测试和现有五组回归中通过，12 对交替测试的若干高位场景回退 15–25%，不合入。

## 2026-12-29 17:23:40 UTC+08:00 | P0 · 时区链接判断和元数据打开共用本次客体路径

- 第 204 轮日志有 36,079 条 lstat64 或 fstatat64 同行含两个路径标记，lsd 和 containermanagerd 合计 23,652 条。原来系统数据卷不跟随链接时，先读客体路径检查时区虚拟链接，随后又从同一地址读一次以打开元数据。复用同一次拷入的字节，保留目录基准、时区特例、描述符分配、权限、ACL 及关闭路径；不跨系统调用缓存。诊断只记录一次 path。
- 新增 Windows 原生回归覆盖目录及已关闭 dirfd、跨页边界、EFAULT、ENAMETOOLONG、时区链接、搜索 ACL 动态授权与撤销、扩展状态及 EMFILE。native_memory 全套通过。两版用同一夹具和真实 24C69 的 +VERSION、Setup 清单、缺失路径和相对路径交替 8 对，每个场景每版每轮 1,200 次。四个不跟随链接场景的路径开头读取次数均 2 → 1，线程周期配对中位比分别 0.977、0.970、0.985、0.979。跟随链接对照 0.958–1.001，不能把全部差值归给改动。证据在 build/p0/stat-copy/s02 和 p01/m172242。下一轮从新卷核对启动及日志。

## 2026-12-29 17:38:52 UTC+08:00 | P0 · 第 209 轮 VFS 及换像通知完整负载复测

- 补录第 209 轮与第 204、208 轮的阶段、工作量和资源对照。第 209 轮与 204 完成 76 个应用、340 个扩展，建库阶段 3,011 次清单打开的多重集和 25,089 次元数据查询序列一致。扩展段约短 7.89 秒，主库打开及 Setup 首时钟分别晚 11.88 和 22.24 秒，未通过 180 秒交互验收。
- 第 209 轮最终宿主通过 158 项启动测试、固件检查及 10 项客体回归。53,533 条 lstat64、4,068 条 fstatat64 未发现重复路径标记。第 204、209 轮按同一服务、换入镜像、退出原因及次序配对 365 次，错误换像警告 290 → 0。两次 replicatord 仍退出，不能把警告消失当作重启消失。
- 记录第 209 轮 Setup 532 B 请求经 profiled 接收、审计、无可见回复和 RunningBoard 终止证据。约 15 秒时钟空白不能直接归因于等待。报告、采样限制、复核命令及原件入口已更新。

## 2026-12-29 17:54:12 UTC+08:00 | 合并已验证的性能改动并统一 P0 基线

- 将 perf/phase5a-host 截至 8c49f54 的 20 个提交合入 main 的 bd5b314，保留 24C69 tccd 权限与 Sandbox 修复。按时间保留两个分支的全部记录。代码与测试自动合并，合入进程换像及查找、Mach IPC 缓冲和解码、VFS 属性和路径读取、x64 ARM 撤销执行权失效及首写优化。先前已撤回的路径组合和大批轮询排列保持撤回。
- 双向核对合并树并运行 git diff --check。第 209 轮来自合并前的性能线，未通过交互验收。第 210 轮在独立目录运行，探针和构建产物不进主线。合并后性能分支从新 main 继续，单独复核组合构建、回归与新卷基线。
- 本机 Xeon E3-1275 v5 仅全新卷首次手动初始化暂按 Windows 接受启动请求到同轮原版 Setup 可见、真实输入并得到客体响应严格小于 300 秒。保留 180 秒对照，不改变其他模式、其他主机、日常启动、客体看门狗、权限、完整服务或正常时钟。

## 2026-12-29 18:20:22 UTC+08:00 | 以合并后的 main 为性能线基准，复测第 211 轮

- 按用户要求先将已完成的性能线合入 main，再将 perf/phase5a-host 快进到 823c9b9。合并宿主通过 160 项 Python、10 项客体进程、普通应用文件操作、TCC 静态信任、5 组 ARM、目录、端口和原生内存回归。未覆盖主线上的两份未跟踪文档。
- 第 211 轮新卷 724 项服务，tccd 从旧版 19 次启动变为一次，未报告 Sandbox 退出，仍有一条 launchd 断言。对比 209，主库打开由 393.296 变为 485.602 秒，扩展期间宿主占用由 6.21 变为 7.91 核，交互目标未达。第 210 轮属于隔离诊断。正式验收按本机首次手动 300 秒和历史 180 秒分别读取同轮结果，保留通用默认值。
- 私有管道常见行单独编码的 2,048 行重复测试中，6 对 CPU 周期全部回退，未合入。仅复用端口顺序的另一试验在高频插删下重建成本偏高，未合入。继续测每批当场准备查询的成本。原始数据和报告位置见 docs/phase5a-p0-performance.md。

## 2026-12-29 18:29:38 UTC+08:00 | P0-3 静态复核 Mach 监听登记和空闲等待

- 按用户最新范围只静态阅读 P0-3 和复核已有证据。新增 docs/phase5a-p0-3-waits.md，拆分客体执行、后台扫描、唤醒、发送可写登记、元数据写锁及回退分支。未更改运行时，未启动第 212 轮。
- 第 211 轮 profiled 最后 512 次扫描中，registered 增加 512 行，stable 与 wakes 均未增加。第 210 轮 2603 端口曾收到 logd 的消息，不能据非空快照认定是 Setup 回复阻塞。第 209 至 211 轮的后台累计快照平均扫描墙钟 1.062 → 3.093 毫秒，仍缺 CPU 与同步等待分解。优先记录重复确认与实际交付，并核对混合查询失败后 48 毫秒退避的覆盖条件。

## 2026-12-29 18:32:39 UTC+08:00 | P0-3.1 避免重复写入满队列发送监听

- P0-3.1 在原快照锁内按请求次序登记发送可写监听，去掉临时三元组向量和第二次遍历。对象与任务两层 BTreeMap 使用 entry，同名不写，不同名按最后一次有效登记更新。每次仍验证任务、发送权、满队列和事件句柄，保持容量满时已有登记可更新、新登记返回未确认的行为。未缓存队列状态，未改变唤醒与超时。
- 增加对象表和每对象任务表满载、别名往返及连续 32 次真实私管登记测试，确认重复登记不触发事件，出队后仅唤醒一次。Release 模式内核 52 项、桥接 42 项均通过。此次只做定向测试，不跑整机。

## 2026-12-29 18:36:22 UTC+08:00 | P0-3.2 合并远端回复权死亡监听的类型查询

- P0-3.2 把普通系统扫描中已经订阅死亡通知的远端发送一次权按本地名称顺序分批查类型，每批最多 256 项。处理顺序仍早于接收队列扫描，死亡候选释放前重新验证。无订阅时直接返回，单项、定向收件、非系统通道仍逐名检查，批量失败后本次扫描余下部分走原路径。没有跨次缓存、延长轮询或改变发送超时。原 once 查询计数继续按订阅名称计数。
- 在 trust_ports 的 --service-bootstrap 下增补真实私管用例，涵盖 258 个订阅、重复扫描、逆序销毁、跨批按名称顺序单次通知及存活权真实回复。第一版测试在收件前遗漏消息唤醒与计时器处理，补齐后基线与候选均通过。用新桥复测默认、--boot-statuses、--service-bootstrap 和 --hybrid-notify 均通过。
- 隔离计数版本在同一 0a2112e 桥上交替 6 对。每组 258 个仍存活的订阅、16 次强制扫描，类型查询从 4,128 次标量变为 32 次批量，均覆盖 4,128 行。扫描总墙钟中位数 148.614 → 3.152 毫秒。强制批量入口失败时，每次扫描失败一次即回退，4,128 次标量检查及后续通知和回复通过。原始记录 build/p0/waits31/measureA.log。仅统计该定向负载，不代表 profiled 实际持有相同数量的订阅，也未消除发送可写状态的必要同步确认。未跑整机冷启动。

## 2026-12-29 18:46:15 UTC+08:00 | P0-3.3 非空队列追加通知与后台同步确认退避

- 针对 profiled 历史记录中的两种情况分别处理。原来空转非空有事件，已有队头时追加消息却没有。私有 boot_poll 新增可选 0x100，核验接收权和同一唤醒事件，在读取深度的锁内登记一次性追加提示。重复登记只保留一位，入队触发后清除，实际出队或接收事件换绑时清除。发送权看不到远端深度。保持队头可见和定向取件，不缓存状态或代收消息。
- 后台 quiet 到 7 才请求新字段。所有批次静止且通知覆盖完整，连续 32 次后兜底为 48 ms，支持新协议且连续覆盖 64 次后为 96 ms。事件可提前唤醒，重置后恢复 3 ms。未确认的非空、权利检查、NO_SENDERS、已订阅回复、不可检查队列和失败快照均不延长。旧桥保留原上限，混合请求失败时先去掉新字段重试。未修改客体时钟、发送期限、前台扫描、服务或权限。
- Release 内核 52、桥接 43 项通过。首次新增测试失败于辅助函数未识别新字段，补独立深度比对后通过。native_memory、trust_ports 默认、--service-bootstrap、--boot-statuses、--hybrid-notify 通过。真实私管保持第一条消息，进入延长周期后追加触发事件，恢复短周期并按 98、99 顺序收件。旧 DLL 同样通过服务引导与批量状态回归。
- build/p0/waits33 下 bench.ps1、send.ps1 从 trust_ports 隔离生成计数程序。每种负载同一 EXE 切换 waits31 旧 DLL 和本次 DLL，先旧后新再反序，预热 75 次后按真实定时器取 4 秒窗口。保留单一队头时扫描从 127、128 次降为 36、36 次。空收件箱配一条满队列发送监听时确认从 64、64 次降为 36、36 次，解除拥塞后均正确交付 SEND_POSSIBLE。见 b1.err、s1.err、reverse.log。旧桥走兼容路径，数据仅适用这两种事件覆盖完整的负载。第 211 轮 profiled 最后 512 次 extended 为零，其他未覆盖的权利或通知仍可能限制收益。未复现完整 profiled 权利集合，未跑整机冷启动，不据此判定 P0 验收。

## 2026-12-29 18:57:44 UTC+08:00 | P0-3.4 重复 Mach 状态批次的回复编码复用

- 在 977aed1 上只改私有 BootPoll 服务端。沿用请求字节比较标志，仅对 128 至 2048 行重复查询保留上一组结果。每次先执行内核查询、权利检查、事件重登记与撤销检查。新结果两列、行数和顺序完全相同才写出上一条完整长度前缀 JSON 帧。首次重复建立记录，连续第三次起可命中。发送成功后移动结果向量，每条活跃管道额外保留至多 16 KiB 的行数据。原输出缓冲仍按 65536 字节容量释放。其他请求和错误清除记录，改写前失效，未更改时钟、轮询间隔或公有协议。
- 先测 16 行起的版本，16 行同管道稳定查询未见可靠收益，改为 128 行起，小批和变化请求直接走原编码器。最终 Release 内核 54、桥接 44 项及 trust_ports 默认、--boot-statuses、--service-bootstrap、--hybrid-notify 全通过。新增逐字节对照含边界、单列变化、普通回复与错误穿插、短写失败。真实管道的 256 行连续查询验证外部入队、销毁及本地出队后可见最新状态。
- build/p0/waits34b/encoding.log 为隔离内存写入试验，含结果向量复制和写入 Vec。稳定 128、512、2048 行每次取 10 轮排序第 6 项分别 1739→162、6526→326、24957→1418 ns。该数据不能替代整次管道往返。paired-results.log 在同进程同管道交替切换编码路径，12 对稳定批的进程周期比中位数为 0.9361、0.9256、0.9132。
- all.log 为独立 Release 测试程序与 977aed1 的 12 对私管往返，前后两组六对交换起始顺序。相同稳定批量的配对墙钟比为 0.9512、0.9344、0.9016，CPU 周期比为 0.9735、0.9361、0.9109。每 16 次切换类型时三档周期比为 0.9720、0.9509、0.9437。小批和逐次变化没有普遍收益。16 行稳定查询前后两组周期比分别 1.0806、0.9326，合计 1.0036。128 行末项逐次切换深度和发送者检查时独立程序周期增加 9.22%，同管道增加 0.43%，无法将差异完全归因于编码。保留重复大批路径，实际工作量分布及净收益待验证。原始试验在 build/p0/waits34，最终在 build/p0/waits34b。未跑整机冷启动，不代表 profiled 或整机达标。

## 2026-12-29 19:12:59 UTC+08:00 | P0-3.5 元数据与持久化锁的跨进程释放通知

- P0-3.5 从 685ba59 的 FileLock、PersistLock 及保存后重新获取 FileLock 入手。原先让出四次后 Sleep(1) 重试，释放时没有通知。每棵启动树新增两个匿名自动重置事件，随共享映射向系统子进程传递，普通应用子进程不传并拒绝该输入。进程内按映射地址绑定，最后一个视图别名释放时解绑。变更了宿主内部 Startup 结构，父子须同构建，未变更磁盘格式。
- 锁字低位持有，高位记录登记等待者。登记后再次原子尝试，释放观察到等待者才通知。信号不授予所有权。保留四次让出、原 4/8 秒等待预算、保存后的无限重取及无期限参数为零时的原计次路径。事件不可用退回 Sleep(1)，事件等待按剩余预算最多 16 ms 一段，防止漏提示后一直睡眠。未改变权限检查、快照世代、写入、刷新、原子替换与失败返回。异常退出可能留下多余登记，导致额外提示，仍不能抢走持有位。
- 独立计数原型的无竞争加解锁约 17–18 ns，改用同一原子字后保留较低固定开销的方案。最终基准在 build/p0/waits35final。六对交替顺序、每种锁每版每轮 96 次跨进程交接，父进程用高精度计时器持锁约 2 ms，记录释放前至子进程取得锁后的间隔。各轮 P50 中位数 FileLock 13041→30 µs、PersistLock 13051.5→32.5 µs，P95 中位数分别 13274→72 µs、13214.5→77 µs。此为本机受控交接试验，含调度与定时器粒度，不含真实落盘。六对每组 300 万次无竞争加解锁中位数分别 11.012→15.134 ns、11.162→14.938 ns，增加约 4 ns，另有每个共享映射子进程最多两个额外句柄。详见 handoff.cpp、fast.cpp、data.log、summary.log。
- 最终 x64 优化宿主编译、native_memory 及 10 项隔离子进程夹具通过。覆盖视图生命周期、误提示和超时、双锁独立、四等待者互斥、持久化阻塞时元数据可用、旧世代拒写、嵌套创建与换像。首次构建修正了 move-only 清理器构造，补齐测试目录 spawn.o 并修正构建后工作目录再跑通过。见 m1.log、spawn.log。未跑整机冷启动，未测真实磁盘时延、服务锁失败率和启动净收益。

## 2026-12-29 19:24:36 UTC+08:00 | P0-3.6 后台空队列与同级进程退出等待

- 从 55b5599 延续后台空闲优化。在已连续完整覆盖 64 次的基础上，仅当批内均为空接收队列、有深度事件确认、没有待发包、发送监听或继承通知服务时，连续 16/32 次合格复查后将宿主兜底从 96 ms 分级放宽到 192/384 ms。事件仍能抢占，运行中仍按 3 ms 探测提示。稳定积压、未确认、权利变化、混合回退和活跃队列不进入该延长路径。若事件失效，最慢兜底复查间隔会变长。
- 后台服务空闲且最早截止来自工作队列时，把已获授权的 EVFILT_PROC 同级进程 NOTE_EXIT 句柄与原定时器、Mach 事件放在同一等待集合。仅移除能由句柄覆盖的 16 ms 探测，收到提示后沿原逻辑重查并单次交付。保留更早的客体定时器、端口和其他等待截止、25 ms 取消检查、执行预算及最多 1 秒的退出检查兜底。实际子进程、可运行线程、满集合未覆盖项和等待失败走原检查。未新增进程访问权限，未改时钟、服务和看门狗。
- 在 build/p0/waits36 隔离编译旧版与候选，复用同一桥接 DLL、真实私有 Mach 管道及宿主等待函数。强制预热 110 次后交替 6 对，每个 2.4 秒无工作窗口结束后发一条消息，验证收到正确消息。退出场景用手动复位事件模拟已授权进程句柄的持久信号。两版仅在隔离副本开放测试访问。stage.py、bench.cpp、verify.ps1、v1.log、summary.py、summary.log 可复核。等待返回计数包含窗口结束的一次，非全系统唤醒数。
- 纯空队列等待返回中位数 25→7，扫描 24→6，QueryProcessCycleTime 配对降幅中位数 70.01%。同时监听退出时返回 167→7，扫描 24→6，周期下降 89.82%。从发送开始到队列就绪的中位数分别 138→141、138.5→111 µs，最大值 200→338、158→162 µs。退出提示至就绪中位数 6602.5→46 µs。每组延迟样本仅 6 个，不能据此断言尾延迟改善。
- x64 优化宿主构建、native_memory、10 项隔离客体子进程测试、trust_ports 默认和 --service-bootstrap、--boot-statuses、--hybrid-notify 均通过。新增测试覆盖退避恢复、等待集合容量、句柄去重、一次性交付及 EV_EOF。首次退出测试把另一个进程的映射作为输入被拒，改由测试进程加载映像并自行分配后通过。没有整机冷启动，未验证真实服务工作量分布、整机 CPU 或首次交互。

## 2026-12-29 19:28:44 UTC+08:00 | P0-3 完成，进入 P0-2 进程启动与宿主承载

- 按用户要求把 P0-3 六项开发与定向验证统一标记完成，列出六个提交及整机回归关注点。性能分支转入 P0-2，整机交互验收保持未通过。
- 从第 210 轮 614 条初始映像分段记录复核六列分位数。第 211 轮没有这组分段，119 次表满记录均在 480 秒及以后的统计窗口。先拆首次映像准备与客体加载，再独立核对后期槽位回收。已用脚本校验历史数据、六项提交的祖先关系及 git diff --check。仅更新文档，未启动整机。

## 2026-12-29 19:40:35 UTC+08:00 | P0-2.1 首次映像准备与常驻桥接导出复用

- 系统模式下让 Image 持有本次校验的只读 dyld 快照，按段选择主程序或解释器，省去拼接 1,447,456 字节及可能的主程序重分配。保留独立运行的连续布局、签名校验、地址预算、段权限和私有客体映射。已有 boot session 时不再额外创建独立会话。
- 进程内常驻桥接 DLL 的子进程绑定复用 9 个导出地址，免去空析构控制块分配。普通可卸载连接仍独立解析，首次装载和 RPC、身份、端点生命周期不变。
- Release 宿主编译通过。loader_cache 覆盖缓存替换后快照、越界拒绝，并逐段比对 24C69 xpcproxy、lsd、profiled、SpringBoard、Setup 的数据、地址、权限和入口。10 个隔离子进程测试、4 组端口测试通过。
- 本地 build/p0/start21/ab1.log 每项 8 对交替进程，每进程 100 次取均值。已读文件与已缓存解释器的解析加拼装中位数依次为 466→3.9、460→4.6、1106→27.7、513→3.8、2145→59.2 微秒，不包含磁盘读取和实际客体映射。24 对 DLL 首载 2.625→2.496 ms，首次附加 346→352 微秒，已附加端点重复绑定 10.87→0.74 微秒。paths.log 另测 48 对绝对路径与原搜索，配对耗时比中位数 0.996，未采用。无首次 DLL 加速结论。
- workers.log 交替 24 对隔离 spawn 夹具，使用填充到同等文件大小的探针解释器，核对子进程输出。首个子进程 image 中位数 4.433→4.165 ms，setup 1.292→1.388 ms，load 2.313→2.286 ms，image+engine+setup+load 8.269→8.244 ms。整体近乎持平。未跑整机冷启动，启动拥塞与整机验收仍待验证。

## 2026-12-29 19:53:43 UTC+08:00 | P0-2.2 并发启动与槽位回收定向验证完成

- 第 211 轮首次表满后仍有 71 条指定 PID 成功回收与 70 条带 host-pid 的创建。119 条表满只涉及 22 对 coalition ID，未认定为 119 个不同服务失败。前 300 秒没有表满记录。
- 保留 192 槽配置。BootWorkers 跳过已占用槽上的原子写尝试，空槽仍由 CAS 竞争。Table::wait 指定 PID 复用单调有序查找，组及任意子进程维持原顺序。未改变退出通知、回写、权限或回收时机。
- Release 编译、codesign 含首中尾槽复用及角色和挂起计数隔离、10 项子进程回归通过。build/p0/start22/ab.log 的 18 对隔离满表对照中，尾槽回收再发布、指定缺失 PID、存活 PID 非阻塞等待的中位均耗分别由 1082.5、106.5、1184.5 降至 167.5、13、1085.5 ns。测试副本开放表内部以注入重复句柄，另验证已退出进程回写失败保留、成功后释放和组选择。未运行整机冷启动，不据此判断实际拥塞消除。

## 2026-12-29 20:16:20 UTC+08:00 | P0-2.3 精简 LaunchServices 扫描中的只读属性查询

- P0-2.3 按客体请求字段精简只读元数据句柄查询。保留逐次打开、链接检查和原 FileIdInfo 身份来源，使用本次打开已确认的对象类型。数据卷及权限、时间、大小等请求维持完整检查，不缓存目录或预建索引。
- 第 211 轮 24C69 的 27,158 条固件属性调用顺序回放，每遍命中 18,139 条，少调用 36,278 次 Windows 属性查询。25,089 成功、2,069 失败，返回码与精简路径所有字节一致。原流程每遍 1,213 条动态访问时间变化，旧版连续运行也相同，其他字节一致。
- 本地 build/p0/start23 的 replay.log、repeat.log 各 8 对。首组前两段误按打开次数划分，复测按不同应用划分，核对整批与扩展段请求一致。整批首组独立中位数略慢，复测改善。合计 16 对中 13 对整批改善，墙钟配对中位降幅 4.27%，扩展至主库打开区间的属性回放降幅 4.57%。详见 docs/phase5a-p0-performance.md。
- native_memory 含新增 0x2b 名称与 stat 身份对照、Release 宿主及 10 项隔离子进程测试通过。未跑整机冷启动，未测真实建库、注册和交互耗时。

## 2026-12-29 20:28:34 UTC+08:00 | Phase 5A · main 合并 P0 与 P1

- 从 823c9b9 合并当前 P0 f5ac43a 和 P1 1863278。Git 写索引时有锁竞争，经核对 Unicorn 文件及完整暂存树与 merge-tree 的结果 4ef65a2 一致，保留两侧句柄检查和全部开发记录。
- 计划基于合并提交重新构建 x64 宿主，使用 24C69 和独立新数据卷串行冷启动第 212 轮，结果另记。

## 2026-12-29 20:44:16 UTC+08:00 | Phase 5A · 合并后第 213 轮首次初始化未通过

- main a83fc0f 重新构建 x64 Unicorn、宿主及 Release IPC 桥和 sessiond，通过 24C69 --check-system。第 212 轮因运行目录漏放 iUWPGPU.bundle 而回退 CPU，正常关闭并作废。核对 GPU 包哈希后使用新目录和新数据卷重跑，未拼接两轮证据。
- 第 213 轮 fresh-manual、D27AP 24C69、正常时钟、网络关闭、390x844@3、192 槽，RTX 3050 scanout=1。跟踪 724 项服务，未禁用作业，219 项镜像获验证。600 秒预算到期，宿主退出码 125，客体运行计时 605.15 秒。未观察到 Setup 镜像启动、窗口首帧、输入或响应，300 秒目标及原验收均未通过。
- 按 launchd 首个时钟陷阱对齐相邻时钟采样，lsd 的 76 个应用首次打开区间约 65.63–106.65 秒，340 个 ExtensionKit 扩展约 180.27–441.04 秒。与第 211 轮相比，扩展区间从 264.11 秒缩至 260.78 秒，主库 open 从 485.60 秒提前到 444.87 秒，SpringBoard 主线程恢复从 485.83 秒提前到 445.15 秒。扫描顺序摘要不同，单轮不能归因。launchd 首次 child-table-full 约 431.59 秒，全程 203 条，前 300 秒为零。后续优先查扩展扫描及主线程恢复后到 Setup 拉起的依赖。
- 本机证据在 build/phase5a-all-213 下的 phase5a.json、acceptance.md、local-first-manual-300.json 和 build/merged213 下的 host.jsonl、milestones.log、binaries.json。未清理现场。

## 2026-12-29 21:12:07 UTC+08:00 | P2 · 引入 iDroid iOS 服务配置与独立验收

- 参考 tiann/iDroid f8799cc 的 launchdDisabledLabels，固定 163 项 iPhone 标签。24C69 现有安装清单匹配 161 项。通过新数据卷的 launchd disabled.plist 应用，固件、独立签名和 Setup 模式保持原样。复用卷检查配置一致性，不重写已有设置。
- Phase 5A 采集器增加 --service-profile idroid，PowerShell 接口增加 -ServiceProfile idroid。默认 full。单独标记轻量模式，即便报告未列出禁用项也不能通过全服务交互验收。
- test_phase5a.py 77 项、test_boot_acceptance.py 15 项通过。启动同机基线 build/p2/full1，等待实测。本提交仅覆盖服务清单，进程空闲退出和资源测量另记。

## 2026-12-29 21:34:31 UTC+08:00 | P2 · 移植 iDroid 空闲退出与压力判断

- 参考 iDroid f8799cc 的 kernel/proc.cpp 和 proc.h。PID 1 在已有等待循环中根据 Job 活动进程数、最小化时长、可用内存及分页文件实占选择预算。普通前台档超过 80 个进程后按 120 秒空闲时间筛选，带延迟标志的服务等 240 秒。未新增常驻线程。
- 只处理明确允许空闲退出且在当前映像内主动从忙转闲的系统服务。遇到新消息、忙碌、角色、挂起或 RunningBoard 保护时阻止退出，解除保护后重计空闲时间。保留客体 wait4、信号状态和短期重启保护。没有移植 Android 强行结束 App 的逻辑。
- 根入口 test.ps1 支持 -ServiceProfile idroid 和 Phase5A 的 192 进程预算。采集端分别记录启用、请求、实际回收及 launchd 拒绝的覆盖。默认 full 不启用，支持显式 --idle-exit。
- 用户要求停止整机测试时已停止本次进程树，确认无 iuwp.exe 残留。停止前记录了 6 次请求、5 次实际回收，退出码 4294967295 属于人工停止。该轮早于保护解除重计时修改，不能作为最终启动验收。后续只做离线验证。x64 优化编译、静态系统检查、签名和原生映射测试均通过，Python 启动采集 78 项、验收 15 项和根入口 2 项通过。

## 2026-12-29 21:46:11 UTC+08:00 | P2 · 移植 iDroid 的 iPhone 任务筛选并接入 WSApple 日常启动

- 固定 tiann/iDroid f8799cc5d0cb528124d74c1b725756ac34132455，按 tools/fwprep/launchd.go 的 pruneSystemJobs 和 data.go 的 disableSystemDaemons 处理核心、chronod、闹钟、提醒事项、事件例外、缺失 App Cryptex、账户服务及旧覆盖。清单 163 个禁用标签，另有 58 个移除旧覆盖的标签。保留原版 Setup 流程，不注入 Android 专用服务或选装包。
- 本地 24C69 离线解析出 738 条定义，禁用清单命中 161 个标签共 163 条定义。保留的 575 条中核心 38、chronod 1、保留 RunAtLoad 2、按需 534。通过 iNT/tests/idroid_services.py 可生成 JSON 分组、宿主 TSV 和独立任务字典。未写入固件或改动信任缓存。任务条数不代表已启动进程数。
- 日常入口 wsapple.ps1 ios --boot --service-profile idroid 在独立数据卷同步 disabled.plist、涵盖迁移标记及旧覆盖恢复，准备器退出后由已验证的 PID 1 在进程创建前应用宿主限制。Phase5A 使用同一生成器并分别记录请求、拒绝、延后和真实回收。默认 full 及手动 Setup 语义保持原样。
- 受签名注册表的边界约束，Windows 层按代理参数、服务名或唯一直接路径拦截禁用项，按 PID 1 控制台的即时启动原因取消被裁掉的主动触发。未知原因、过期记录和真实 Mach 请求放行。此实现不能消除 launchd 重试，fitcore 推送端点和 spaceattributiond 设备树条件仅在独立任务字典生效。
- 用户要求在做完前不跑冷启动和完整启动，未新增启动或对照。标准 x64 宿主与私有桥构建通过。通过 54 项 IPC、44 项桥接、80 项 Phase5A、84 项 boot、2 项根入口、1 项模块、C++ 签名与原生内存测试。用无客体参数替身验证新卷和复用路径，用实际 24C69 TSV 离线验证 163 个禁用标签与触发例外。未验证最终启动耗时、资源降幅或 Setup。

## 2026-12-29 21:59:00 UTC+08:00 | P2 · iOS 系统启动默认使用 iDroid

- WSApple 的 ios --boot 和 Phase 5A 常规采集在没有指定服务配置时默认采用 iDroid，同时启用空闲退出。显式 --service-profile full 仍可使用完整服务卷，沿用原来的数据卷隔离检查。单独指定 --disable-missing-jobs 时继续采用该诊断的独立覆盖表。
- 同步入口说明和离线测试。80 项 Phase 5A 离线用例、2 项根入口用例、PowerShell 语法及 24C69 静态系统检查通过。未修改原生执行器、启动预算和验收门槛。
- 按用户要求仅安排一次第 214 轮新卷手动首次启动，沿用第 213 轮的 600 秒预算、正常时钟、GPU 窗口与 192 槽，用默认配置采集计时。证据目录为 build/phase5a-all-214 和 build/merged214，结束后仅报告结果。

## 2026-12-29 22:45:21 UTC+08:00 | P2 · 对齐 iDroid 按需服务的启动判断

- 复核第 214、215 轮，已裁掉的触发条件仍对应 137 和 281 次成功启动。两轮的 servicePolicyDeferred 均为空，PID 1 的 launching 通知在宿主创建进程后才写到控制台。删除控制台观察和两秒缓存，避免漏判或把前一次原因用于后续请求。
- 保留 iDroid f8799cc 的 iPhone 服务清单。仅在已验证的系统 launchd 提交服务 posix_spawn 时，依据 24C69 的 LC_UUID 和运行时映射基址只读查询待启动任务。核对链表反向链接、完整标签、尚未分配的 PID 和唯一性。按任务规则延后 speculative、semaphore、xpc event，在分配 PID、传递端口和创建 Worker 前返回。禁用项独立拒绝，保留 Mach 请求、事件发布和显式启动，不改变 full 配置及换像逻辑。
- 版本不匹配、读取失败、重复标签和未知原因时放行受触发限制的请求。Phase 5A 新增 servicePolicyActivations 和 servicePolicyUnresolved 区分布局支持与无法识别的请求。未修改 Apple 固件、签名注册表或信任校验，原版 launchd 仍可能重试。fitcore 推送端点和 spaceattributiond 设备树条件仍仅在离线任务字典中调整。
- x64 构建和 24C69 静态系统检查通过。C++ 策略、签名及原生内存测试通过。Python 离线测试通过 80 项 Phase 5A、84 项 boot、2 项入口和 1 项模块检查。编译器仍提示既有的 imeCaret 初始化警告。
- 在隔离内存中单独执行本机 24C69 登记启动原因、插入和移除待启动任务的 ARM64 指令。用历史日志中的标签与原因构造任务，核对原生策略与 24C69 TSV。第 214 轮延后 137、放行 285，第 215 轮延后 281、放行 516。合计 384 次 Mach 请求全部放行，另测 163 个禁用标签和 7 个保留样例通过。回放样本不含历史进程内存，计数为请求次数。按用户要求未冷启动或完整启动，未实测进程数、内存和耗时变化。

## 2026-12-29 23:17:36 UTC+08:00 | P2 · 修复窗口 GPU 配置、BGRA8 默认值和首帧前的服务等待

- 静态核查第 216 轮。宿主目录已经有 wsm_reims.dll 和 Runtime/System/iUWPGPU.bundle，但未传入 WSM_REIMS_DLL，窗口跳过了 GPU 初始化。系统窗口和独立 GPU Worker 现在优先使用显式路径，缺省时只查宿主同目录的固定 DLL。-SystemGpu 构建可配套工作区已生成的桥库和系统插件。探测失败会释放 GPU Worker 并回退 CPU。无窗口和独立应用仍沿用原选择规则。
- 参照 tiann/iDroid f8799cc 的 seedManagedGlobalPrefs，iDroid 新卷在 Managed Preferences/mobile/.GlobalPreferences.plist 缺省设置 CAEnableDeepFramebuffer=false。系统显示出口要求 BGRA，保留图层中间格式支持。日常入口复用已标记的旧卷时只补缺失的键，保留已有值。Phase 5A reuse-data 不写入此偏好。保持 full 配置、Setup 流程和签名固件不变。
- 第 216 轮 SpringBoard 在约 306.64 秒查找 com.apple.sessionservices 后向端口 47703 发出 216 字节的同步请求，主线程直至退出才收到端口销毁通知。提供该服务的 liveactivitiesd 被按 xpc event 延后 115 次。第 215 轮同类同步请求收到 liveactivitiesd 的真实回复。现仅在准备延后时核对本次 posix_spawn 已验证的受监视端口，检查本地队列及会话中的队列深度。若已有消息则放行当次启动，保留消息、顺序和审计身份，不放宽禁用项。Phase 5A 新增 servicePolicyDemand 计数。没有把特定服务设为常驻。
- x64 系统 GPU 构建、24C69 静态检查、服务策略、签名、原生内存、端口、跨进程队列、81 项 Phase 5A、84 项 boot、2 项入口和 1 项模块离线测试通过。独立 GPU Worker 在同目录查找及显式路径下通过。IOSurface、BootPanel、DirectComposition 测试验证了 D3D12 GPU 提交、CPU 回退和切回 GPU。编译中仍有既有的 imeCaret 初始化及 Winsock 头文件顺序警告。图形测试有颜色转换精度提示。
- 只读取既有启动证据，未启动 iOS，未改动第 216 轮数据卷。尚未通过完整启动确认 SpringBoard 的真实首帧、Setup 或交互。

## 2026-12-30 00:04:22 UTC+08:00 | P2 · iDroid 默认跳过 Setup 并关闭客体锁屏

- 日常启动和 Phase 5A 新卷共用 iDroid 的主屏偏好。将 Setup 标记为已完成，设置 ForceNoBuddy，按固件版本补充迁移记录，通过托管 SpringBoard 偏好设置 SBDontLockEver 和 SBDisableHomeButtonDoublePress。保留原版 SpringBoard 的主屏启动流程，不更改签名固件或 Windows 锁屏。
- 日常入口复用已标记的独立卷时同步上述标记，保留原语言、地区、迁移历史和其他偏好。新卷采用 iDroid 的 en-US 和 en_US。保留 Phase 5A 显式 manual、只读 reuse-data 和 full 原有行为。未默认启用主屏诊断选项。
- 82 项 Phase 5A 和 15 项启动验收离线测试通过。在临时目录用 24C69 固件清单连续准备两次，Setup、迁移、SpringBoard 和显示偏好逐字节一致。未做冷启动，主屏实际显示和交互尚未验证。

## 2026-12-30 00:21:54 UTC+08:00 | P2 · 统一 iDroid 数据卷准备和客体时区

- 按 tiann/iDroid f8799cc 的 fwprep 补齐新卷容器、用户缓存、日志、时区目录和初始 persona 清单。日常入口与 Phase 5A 自动执行相同的新卷准备，保留 24C69 的 DarwinDirectory 来源校验。已有用户清单、语言、地区和迁移历史继续保留。没有迁移记录时要求固件提供构建号。
- 托管全局偏好补齐 BGRA8 和 ARKit 无 ANE 的默认值，托管 Core Animation 关闭 Medina。默认主屏配置清理旧版时钟和灵动岛填充覆盖。通过启动会话共享的虚拟链接选择 UTC，已有客体时区优先，UTC 默认位不写入持久化格式，不创建宿主符号链接。
- 新 iDroid 卷保存创建时的启动模式，日常入口复用手动 Setup 和诊断卷时保留向导选择。无模式标记的旧 iDroid 卷日常入口沿用默认主屏策略。旧服务覆盖库可按现行清单补全并清除已恢复项。Phase 5A 的 reuse-data 不补写，报告区分模式和实际的三个 Setup 标记。
- 报告单列仅在离线清单调整的注册项和 launchd 硬件拒绝。保留签名固件和原版注册路径，spaceattributiond 的设备树条件及 fitcore 的推送端点仍未在客体注册时调整。
- x64 宿主编译、24C69 --check-system、原生内存及虚拟时区测试通过。Python 离线测试通过 167 项 Phase 5A 和启动相关测试、1 项模块检查、2 项根入口测试。临时卷使用真实 24C69 清单，日常入口连续两次准备与替身拦截的 Phase 5A 默认入口生成 51 个目录、11 个文件和相同策略。核对原始 launchd.plist 及独立签名摘要不变。未运行 iOS 冷启动，未验证主屏、交互或资源降幅。

## 2026-12-30 00:35:40 UTC+08:00 | P2 · 在注册前应用 iDroid 的三项任务裁剪

- iNT-iPhone-2 计划按每条定义的完整路径和 Label 描述删除动作，区分同名的多个任务。沿用原版缓存加载和签名校验，翻译执行器在 24C69 的 PID 1 解码并取得 LaunchDaemons 字典后、服务导入前调用客体 libxpc。仅删除禁用定义、规则指定的主动触发、spaceattributiond 的 _LimitLoadToDeviceTree 和 fitcore 的 com.apple.aps.seymour 端点。不改固件、独立签名、代码或全局设备树。
- 使用原有的 launchd 身份检查，并核对 UUID、调用位置和四个 XPC 导入入口。逐项检查路径、标签和键后才开始删除，每次删除后回读。成功后撤下回调，释放临时缓冲和计划，保留禁用项拦截并停止按启动原因延后。旧版计划、未知版本和预检不匹配继续走原来的启动策略。删除回读失败时停止，避免发布部分配置。Phase 5A 分开记录准备器计划和 serviceRegistration 实际执行状态。
- x64 日常宿主已重建。24C69 静态系统检查、C++ 注册夹具及签名和策略回归、170 项 Python 离线测试通过。隔离 ARM64 回放对 738 条定义执行 638 次删除，移除 163 条定义、104 个 RunAtLoad、84 个 KeepAlive、285 个 LaunchEvents 及两项特例。保留的 575 条定义与 iDroid 目标字典逐项一致。另用独立 ARM64 程序和本机真实 libxpc 解析原清单并执行删除和回读，确认空间归属服务保留两个端点、fitcore 保留三个端点。原始清单和签名逐字节未变。
- 按要求没有冷启动。独立 libxpc 验证和执行器回放各自通过，尚未在真实 launchd 启动中确认注册时机、实际服务可用性或资源变化。编译保留已有 imeCaret 初始化警告。

## 2026-12-30 01:18:12 UTC+08:00 · 支持 IconServices 使用的 RGhA 半精度 IOSurface

第 219 轮 iconservicesagent 的 17 次 RGhA（0x52476841）分配均返回 -536870206。按像素格式确定元素宽度、默认 64 字节对齐行距与分配上限，跨任务导入也校验相同布局。屏幕输出及 GPU attachment 仍要求 BGRA8，未覆盖 EnhancedGlass 偏好。trust_ports 原生测试通过，覆盖 42、68、84、124 像素请求以及错配元素、短行、错位和容量不足。尚未用真实主屏确认最终图标。

## 2026-12-30 01:21:03 UTC+08:00 · 补齐主屏扩展点并在新卷预置三款原版可移除应用

第 219 轮 lsd 六次查找 ExtensionPointDefinitions.sysexpt 返回 errno 2。按本机 D27AP 24C69 OS 原卷补充扩展点、Poster host、Chrono 支持和三款应用的 80 个目录。原备忘录副本缺少 PlugIns 下的六个扩展，重新提取后 Notes、Safari、Photos 分别有 7、5、4 个扩展。DesiredIconState.plist 的两组原生候选分别包含备忘录和照片小组件。

参照 iDroid stageIntoBundleContainer，在跳过设置的新卷内复制经标识、主程序 SHA-256 及入口资源核对的三个包，生成 class 1 元数据。只读源不移动，不写 LS 索引或图标布局，不向现有卷静默重装。171 项离线测试通过，隔离根 build/home220/root 与 stage-test 已完成实际提取和制卷检查。尚未验收扩展运行、界面和用户交互。

## 2026-12-30 01:23:49 UTC+08:00 · 校验 24C69 可移除应用的签名、程序容器及数据容器

把程序目录的 class 1 元数据和可写数据目录的 class 2 元数据分开。launchd 创建前与 Worker 映射时均按同一卷检查 UUID、应用标识与目录类型，并用原有签名页验证和同版 StaticTrustCache 校验类别 16、CDHash、DER 权限及父进程。只识别三条精确的应用相对路径。备忘录与 Safari 必须携带匹配的数据容器和签名标识，照片按原签名要求不接受额外数据容器。

宿主编译、--check-system、codesign signed-probe 与新增 --staged-apps 真实三包检查通过。隔离副本分别修改元数据 UUID、类别和标识，三次都在读取程序前被拒绝。保留原来的服务和沙盒限制，未用预检代替应用实际使用验收。

## 2026-12-30 01:46:05 UTC+08:00 · 支持已验证移动应用代理换像并按 Metal 能力选择原生渲染路径

第 220 轮首帧 440.109 秒，约 456 秒看见主屏，五款应用和两项小组件已由 SpringBoard 写入 IconState。图标仍为占位，壁纸黑色，小组件空白。尝试打开五款应用时设置、电话实际生成 Worker，备忘录、照片、Safari 都由 xpcproxy 以 0x4240、launch type 3 请求换像，原实现拒绝。合成器多次在相同 QuartzCore 栈因 Metal failed to build compute pipeline 退出，测试最终正常关窗。保留 build/merged220/home-456.jpg、phase5a-all-220 与 build/home220/snapshot 供复核。

新增代理应用请求的独立校验，仅接受原版 xpcproxy 在 mobile 身份下的明确 bootstrap、已核准三包路径、签名和容器，沿用原有换像审计版本和端口交接。共享 UUID 和组校验下移至 runtime，消除模块依赖环。追溯 24C69 原库栈 0x184418e58 的选项字节 0x1edf6ada6 对应 CA_DISABLE_LUMA_COMPUTE。仅为使用系统 GPU 插件的 backboardd 选择非计算、非 tile 的原生渲染分支，iconservicesagent 单独让 RenderBox 使用软件绘制。iDroid 显示准备缺省关闭 EnhancedGlass，已有偏好优先。未强写主屏或合成任何内容。

171 项离线测试、codesign 及原包 --staged-apps 在独立制卷与第 220 轮实卷通过，宿主编译成功。尚待同卷复核画面和交互。

## 2026-12-30 02:05:37 UTC+08:00 · 统一移动应用代理换像的资源参数解析并回放首批应用实参

第 221 轮使用第 220 轮的可写卷，原速时钟、客户端网络。桌面恢复后五款原版图标可见，见 build/merged221/home-after-relaunch.jpg，两个 Widget 仍为白块，壁纸仍黑。设置被看门狗终止，电话读取 contactStore 遇到空值陷阱。两次返回主屏时 backboardd 在 QuartzCore 0x1843d82cc 写入空地址，桌面自动重启。用户窗口关闭后运行时退出 0，报告 build/phase5a-all-221/phase5a.json。

日志 283、664、676 显示备忘录、照片、Safari 都通过了启动类型检查，却在 additional-attributes 阶段失败。把受管启动的限额读取抽成公共函数，覆盖 xpcproxy 的类型 3 SETEXEC，保留角色、线程数、jetsam、节流、端口上限与未知字段拒绝。未修改签名、身份和容器要求。补充实参回放、非法角色和额外字段用例。171 项离线测试通过，x64 构建成功，保留 4 条既有警告。签名测试首次在清理临时目录时失败，同一程序复跑通过，三款固件应用校验通过。运行时验证待下一轮合并进行。

## 2026-12-30 02:12:14 UTC+08:00 · 按审计版本提供 Darwin 进程映像路径查询

第 221 轮 chronod[46] 的 102 次、PosterBoard[127] 的 69 次自身路径请求以及 runningboardd/lsd 的进程间查询均遇到 proc_info_extended_id ENOSYS。对照 Apple XNU bsd/kern/proc_info.c 的 proc_pidinfo 与 proc_pidpathinfo，支持实际出现的 PIDINFO / PIDPATHINFO / COMPARE_IDVERSION。校验完整版本和 1024 到 4096 字节范围，输出带零填充的客体路径。跨进程只使用已观察到的实时审计身份和 IPC 发布的已验证映像。超过桥接上限则省略可选路径，保证原签名信息完整。

新增传输、越界、错误版本、非法路径、写出失败及最大签名载荷测试。签名及三款预置应用、IPC 信任与端口回归、171 项离线检查通过。x64 构建通过，4 条原有警告。尚未确认壁纸和小组件能否恢复。参考 https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/proc_info.c

## 2026-12-30 02:15:36 UTC+08:00 · 持久化 PosterBoard 的壁纸缓存版本属性

221 轮两次写入 com.apple.posterboard.cache.epoch 返回 ENOTSUP，临时文件未能发布为 LockScreenColorConfigurations.plist。为 epoch、osversion、schemaversion 在原有有界扩展属性池保留独立的键编号。只允许平台签名的原版 PosterBoard 对其拥有的客体文件写入，MCM 的五个键仍要求容器管理服务与目录。保留重命名、移除以及文件复用时的身份校验。

有新属性时卷元数据使用 v3，无新属性继续生成 v2。旧程序不识别 v3，测试卷原始 v2 元数据另存 build/home220/snapshot/before222-metadata-v2.bin。原生内存跨进程持久化、不同卷、非法版本与错配键拒绝测试通过。签名与三个固件应用校验通过，x64 编译完成，原有四条警告。尚待运行时确认壁纸是否生成。

## 2026-12-30 02:25:42 UTC+08:00 · 补齐照片启动时需要的 PhotosSwiftUICore 原版资源

第 222 轮在隔离目录使用 CPU 渲染、原速时钟和客户端网络，复用第 220 轮数据卷。主屏第一次观察即为五个原版图标，见 build/merged222/home-first.jpg。chronod 和 PosterBoard 的 102 与 69 次版本查询成功，三个壁纸缓存属性写入及重命名均成功，颜色配置仍为空数组，桌面黑底、白色小组件。Photos[230] 通过代理换像后在 PhotosSwiftUICore+0x7f1c 遇到空资源陷阱。原卷的 Assets.car 实含 VariableBlurMaskTop 等四项，原目录仅有 Info.plist 与签名。

增加框架资源目录的固件准备项和回归断言。同一份 24C69 IPSW 的 Info.plist 哈希相同，已在测试会话中仅补入隔离副本原本缺少的 Assets.car 和 Localizable.loctable，未改动运行代码和安装包。再次点击尚未生成新的照片进程，本次无法凭清单断言功能可用。171 项离线检查通过。

## 2026-12-30 02:28:55 UTC+08:00 · 在代理换像时由宿主核验移动应用数据容器

第 222 轮首帧 205.063 秒，运行 640.044 秒后关窗。宿主数峰值 106，私有工作集峰值 8.16 GiB，整机 CPU 采样均值 89.79%。日志 build/phase5a-all-222/phase5a.json 的退出码为 0，非交互通过。设置 22.7 秒后由原版看门狗终止，电话在 contactStore 后触发 0x100004a74。重复点击照片未产生第二个进程。

Safari 与备忘录的 xpcproxy 已通过资源参数检查，进入容器验证时以移动用户身份读私有 MCM 文件失败。代理路径改为复用现有受限宿主校验器，检查规范的客体目录、MCM 数据类别和应用标识，不向客体提供文件句柄。启动换像仍按签名后二次验证。新增 --registered-apps 对复用卷的真实数据容器进行只读核验。预置与已登记两套应用、错误身份拒绝、x64 构建均通过，保留四条既有警告，尚未进行新程序的运行测试。

## 2026-12-30 02:33:01 UTC+08:00 · 为 launchd 提供子进程的 BSD 详情与唯一身份快照

222 轮 launchd 日志中针对 chronod[46] 的短信息与资源组查询成功，但 PROC_PIDT_BSDINFOWITHUNIQID 返回 ESRCH，随后 pid 域立即被销毁。RunningBoard 请求提示找不到 chronod[46] 的域 29 次、PosterBoard[141] 的域 17 次。尚需验证修复与域销毁的因果关系。

创建进程时由父进程生成并传递初始唯一标识，记录父标识和版本。换像和凭据变化沿用原子身份快照发布程序名、UUID、审计版本，父子用同一时基查询真实创建时间。对子进程提供 192 字节的 BSD 详情。僵尸进程仍由 wait4 回收，仅在请求时可查。新增真实子进程、换像快照、退出可见性回归。签名与两组固件应用校验、171 项离线测试、x64 构建通过，保留既有四条警告。

## 2026-12-30 02:46:49 UTC+08:00 · 为已验证的 launchd 实现直属子进程的只读任务名称

第 223 轮中，launchd 能读取 chronod 的进程信息，随后 task_name_for_pid 对 PID 46 返回 5，原版 launchd 立即销毁 PID 域。上一轮 PosterBoard、chronod 的扩展请求都出现找不到 PID 域的日志。核对 24C69 的 launchd 后，让具备原有启动策略权限的 PID 1 通过自己持有的在运行子进程记录获得本地名称。只支持 PID 和审计身份查询，换像时重新读取身份，不加入跨进程转授表。退出时沿用 unwatch 将引用转成死名，发送原有通知，保留 wait4 回收语义。

离线 trust_ports 通过，覆盖未授权、非 root、PID 不符、换像后名称复用、引用计数、无关进程退出、死名通知及回收后隔离。第 223 轮使用旧二进制，尚未证明扩展能够启动或绘制。

## 2026-12-30 02:48:46 UTC+08:00 · 补齐设置子页、备忘录编辑器及自带应用的固件资源

第 223 轮复用测试数据，CPU 合成、客体时钟除以 4、网络关闭。首帧 243.235 秒，宿主峰值 99，私有工作集峰值 8.06 GiB，最低可用 10.26 GiB。末段同机编译，整机 CPU 含其他负载。主屏最终显示五个真实图标。设置可滑动、返回主屏并重新激活 PID 228，HomeScreenSettings.bundle 缺失使子页空白。备忘录与 Safari 均通过容器核验，前者缺 ICNoteEditorViewController.nib，后者出现 UIImage 返回空 CGImage 的异常。照片已越过模糊遮罩错误，仍因 section/item/subitem 均空触发断言。窗口已关闭，运行退出码 0，截图保留在 build/merged223。

按 D27AP 24C69 实际文件布局在 phase5a.paths 补齐 38 个目录，含五个设置包及签名、NotesEditor 和 NotesUI 的 Base.lproj、照片及通讯录界面资源。Safari 的 19 份图集和本地化文件经完整提取流程的 SystemOS 覆盖卷回退获取。实提 310 个文件，已有 51 个逐字节一致，补充 259 个，不提交固件。171 项离线回归、21 项固件工具测试、签名及实卷应用核验、x64 编译均通过。尚需在新会话验证应用功能、小组件和壁纸。

## 2026-12-30 03:09:30 UTC+08:00 · 在代理换像后由 launchd 核验前台身份并支持小组件的非界面代理

第 224 轮首帧 283.016 秒，时钟除以 4，离线，CPU 合成。主屏最终五个图标齐全。设置子页可用，通知标记从关到开，系统写入 com.apple.springboard.plist 的 SBHomeScreenShowsBadgesInAppLibrary，返回主屏再激活后开关保留。备忘录读到编辑器 NIB 并显示欢迎页，未见继续按钮。Safari 可见起始页，未验证 HTTPS。电话仍在 0x100004a74 退出，照片仍因列表对象均空断言退出。截图位于 build/merged224。窗口已关闭，运行退出码为 0。

RunningBoard 在收到 PID 后首次查询代理换像应用的任务名称返回 5，随后移除任务。WSM 现在区分经核验的代理降权和首次换像。父进程在报告 NOTE_EXEC 前匹配已提交的 CDHash、映像名、版本、UID/GID 和 PID，核准后才能发布前台身份，后续换像不继承授权。另按 XNU spawn_internal.h 的 APP_NONUI 语义，只允许已验签的 root 系统 xpcproxy 接受 0x200，不因此授予前台或扩展换像权限。

IPC 核心 54 项、桥接 45 项、签名及实卷应用核验、x64 构建通过。前台身份与小组件代理变更在本轮之后完成，尚待实机验证。

## 2026-12-30 03:13:10 UTC+08:00 · 按壁纸提供程序的真实身份核验 ExtensionKit 启动请求

第 224 轮的 PosterBoard 已建立 PID 域，原版 launchd 为九个壁纸提供程序请求直接启动。根据实际 spawn 记录解析 APP_DEFAULT 服务的线程与内存限制、MAC 参数和插件容器。只对指定的系统卷路径启用此分支，逐项验证系统版本、平台签名、类别 4、CDHash、签名标识、父进程、mobile 账户与组、HOME 及 PluginKitPlugin 数据容器。宿主子进程启动时复核映像和容器。保持普通应用、一般服务和未识别扩展的检查不变。

x64 构建和签名测试通过。新增 --poster-providers 使用本地 24C69 原始固件和第 224 轮数据卷逐个核对，九个签名各匹配一个类别 4 的容器，错配路径、标识、父进程、散列值、HOME 和类别被拒绝。模拟启动参数可解析 50/30 MiB 两档限制。尚未实测扩展的 MAC 内容及实际渲染效果。本轮共 1092 秒采样，平均 82.01 个宿主、峰值 98，私有工作集峰值 8.17 GiB，最低可用 10.29 GiB，整机 CPU 平均 81.39%，后段包括并行编译。

## 2026-12-30 03:20:25 UTC+08:00 · 接入 SystemOS 信任缓存并校验三项 WebKit 扩展

第 224 轮 Safari 已显示起始页，但 WebContent、Networking、GPU 三项扩展均因附加属性不受支持而失败，且三项均不属于系统主卷信任缓存。将指定 ExtensionKit 直接启动路径复用于这三个固件程序，保留各自不同的包名和可执行名，仍需通过原有的容器、身份、MAC 和启动策略。仅这三条路径在 D27AP 24C69 下读取 SystemTrustCache，核对 SHA-384、trcs 标签、完整路径、签名和类别，避免把覆盖卷的条目加入所有程序通用的信任集合。

固件提取工具支持 -static-trust-cache -volume Cryptex1,SystemOS，完整资源准备流程提取 SystemTrustCache。Go 测试通过，实提文件 3287 字节，与 BuildManifest 核对后的原件逐字节一致。--system-extensions 在有匹配缓存时通过全部十二项真实容器核验，缺缓存时失败。签名测试、171 项离线回归、21 项资源测试、x64 构建通过。旧版提取器与 IPC 桥保存在 build/home224/previous，更新了 iNT/build 下的本地工具。尚未验证 WebKit 进程和 HTTPS。

## 2026-12-30 03:35:10 UTC+08:00 · 按插件身份核验三个小组件换像及系统扩展配置

第 225 轮 CPU 合成、离线、四分之一时钟，已确认五款图标与设置跨轮偏好，证据在 build/merged225/home-initial.jpg 和 settings-badges-persisted.jpg。Safari 换像后 RunningBoard 首两次 task_name_for_pid 均成功，WebContent 的非空沙盒配置被拒，随后 Safari 被原版超时机制终止。桌面仍黑，两个白块。壁纸设置仅见新增，打开图库时 PosterBoard 在 newCommandQueue 返回 nil 后构造字典触发异常。

只允许从已核实的 mobile xpcproxy 按实测 0x4040、launchType=0、显式 bootstrap 和 MAC 请求换入三个精确路径。包容器匹配宿主应用，插件数据目录及 HOME 独立匹配类 4，校验原版类别 0、CDHash、签名标识与 Safari 的 is-init-proc 父约束，不授予前台应用身份。处理 Notes 元数据中的布尔标量。系统扩展按 WebKit 各自签名中声明的配置或暂定的六字节 plugin 精确匹配，实际字符串待追踪确认，其他仍拒绝。未实现完整的 Apple 沙盒解释器。

x64 宿主重建成功，保留四条已有告警。真实卷三应用与三小组件、九个壁纸提供方和三个 WebKit 程序验证及错误路径、身份、容器、哈希和父约束拒绝测试通过，171 项离线回归通过。第 225 轮运行的是修改前副本，尚不能算渲染通过。

## 2026-12-30 03:36:04 UTC+08:00 · 补齐设置入口加载的原版功能包及壁纸教程

第 225 轮进入控制中心页面出现白屏，Preferences 确认找不到 ControlCenterSettings.bundle，设置首页也查找 AmbientSettings、BatteryUsageUI、VPNPreferences 和 WiFiSettings。按 24C69 固件清单显式选择这五个包和签名目录，并覆盖当前机型的控制中心说明与壁纸教程明暗两套资源。隔离提取 18 个目录共 69 文件、6402275 字节，未改写运行中系统卷，也未改变服务、无线网络或 VPN 配置。新增路径断言，171 项离线回归通过。

## 2026-12-30 03:42:24 UTC+08:00 · 分离桌面软件合成诊断与扩展离屏 Metal

第 225 轮复用隔离卷，窗口首帧 246.203 秒，正常关闭，应用进程采样均值 81.26、峰值 98，私有工作集峰值 8.22 GiB，提交峰值 14.45 GiB，最低可用 10.31 GiB。整机 CPU 均值 69.32% 含编译。备忘录前台任务成功，欢迎页可拖动，未见继续按钮。自动报告不判定交互通过。

24C69 的图库 _imageForView: 需要实际 Metal command queue。增加显式宿主诊断开关 IUWP_BOOT_CPU_COMPOSITOR=1，仅阻止 backboardd 继承图形通道，保留其他签名客户端获取 Metal，默认不变。经核验的非前台 widget 在换像后发布自己的签名身份并延迟初始化图形客户端，禁止继承普通应用前台角色，后续换像复位。已验证 69 个新增文件与提取件逐字节一致并追加至隔离卷。宿主编译、开关隔离与扩展签名容器测试、171 项离线回归通过。

## 2026-12-30 03:54:20 UTC+08:00 · 覆盖 backboardd 代理换像并规范插件主目录

第 226 轮查到 launchd 先运行了 xpcproxy，故上一版只看直接启动路径时并未切换 backboardd。原版启动设置期间，GPU 合成在 0x1843d82cc 再次写入空地址，系统重启图形服务后五个图标已恢复，见 build/merged226/home-recovered.jpg。现在只向已核准的代理转发显式宿主诊断开关，在最终换像选取 Metal 设备前再次核对实际路径，并记录选择。

第 226 轮已证实九个壁纸提供方及三款 Widget 均使用 plugin 配置。二者 MAC 解析通过但均获 EACCES，共同的 HOME 校验此前要求启动环境必须显式携带完整插件路径。现依据 MAC 请求的类 4 容器收窄缺省或继承的 mobile 主目录，允许已匹配路径带尾斜线。仍拒绝重复项、其他目录及越界参数，保留镜像、父进程、MCM 身份和 worker 二次校验。增加不记录私有路径的 HOME 来源及元数据结果追踪。此轮没有 HOME 实值证据，需后续验证拒绝原因。独立原版签名及容器、主目录和诊断开关测试、171 项离线回归和 x64 构建通过。

## 2026-12-30 04:15:22 UTC+08:00 · 保留小组件时间线临时文件的只写传递权限

第 227 轮两个原版小组件扩展已运行。chronod 的 27 次时间线文件原子重命名后，以只写打开临时文件，再经 fileport_makeport 导出时均遇到 ENOTSUP。其后另开的只读句柄与待传递句柄不同。保留原本的数据保护类错误，单独修复已确认的文件传递失败。
仅接收 mobile/tmp 下已打开的普通只写数据文件，通过独立的 WSM 接口传递原句柄及访问方式。发送方关闭后仍能使用同一对象，路径仅用于描述符元数据。禁止把写端解释成读端或匿名读写端，拒绝受保护描述符、越界路径及元数据描述符。桥缺少新接口时保持拒绝。
离线 Release 核心 54 项、桥接 45 项、native_memory 及 trust_ports --service-bootstrap 均通过，含发送后关闭、删除后导入、拒绝读取、发送权释放、目录限制和旧类型回归。227 轮仍使用修改前的独立副本，未据此判定小组件已显示。

## 2026-12-30 04:18:34 UTC+08:00 · 隔离 Safari 传给 WebKit 的应用主目录

第 227 轮复用隔离数据，离线、时钟除数 4、软件合成，启动器首次绘制 304375 ms，窗口关闭后退出 0。1183 秒采样中宿主数量均值 92.45、峰值 112，私有工作集合计均值 6.51 GiB、峰值 8.18 GiB。整机 CPU 均值 83.99%，末段有并行编译。五个图标可见，壁纸黑、两个白块，原版设置、Safari、备忘录均出现过 RunningBoard 0x8badf00d。备忘录欢迎页下拉回弹。结果见 build/phase5a-all-227/phase5a.json 与 build/merged227。
WebContent 由 Safari 的 PID 域发起，MAC 和签名约束通过，HOME 检查失败。日志没有原始 HOME，继承 Safari 目录是待验证的推断。仅限已列出的 WebKit 入口和经 MCM 确认的 Safari 类 2 容器，将 HOME、随附的 TMPDIR 和 CFFIXED_USER_HOME 收窄到 MAC 指定的类 4 容器，保留目标签名、容器复验。其他来源仅记录类别。实际 24C69 应用与扩展离线检查、越界、其他应用和壁纸扩展反例、171 项回归及宿主编译通过，编译仍有原有四条警告。

## 2026-12-30 04:29:22 UTC+08:00 · 在会话内传递原版 tccd 签发的隐私服务扩展

第 224 轮电话读取联系人失败。tccd 已查到电话的签名和路径，随后三次请求 Sandbox 5 均返回 ENOSYS。检查 24C69 的 tccd 与 libsystem_sandbox，签发失败会走 Failed to issue Sandbox Extension 分支。该证据没有证明这是电话和照片崩溃的唯一原因。
实现受限的 5、6、7 号接口。仅预先验签且已应用内建沙箱的原版 tccd 能签发 com.apple.tcc.* 服务类，限无附加参数的通用类型或以根为标记的类型。每个随机凭据在本次系统会话内仅能领取一次，客户端持有进程局部句柄，退出或换像清理。保留宿主和客体文件权限、应用容器及服务查找原有检查，不向路径授予权限，不改授权数据库，不替应用决定同意。未实现的其他扩展仍拒绝。
原生测试覆盖类别、主体、跨会话、错误凭据、重复领取、释放、句柄容量。x64 构建通过，仍有四条既有警告。native_memory 和 171 项回归通过。还需在原版应用中验证。

## 2026-12-30 04:32:04 UTC+08:00 · 校验 tccd 查询的在运行应用主程序路径

第 224 轮 tccd 对照片、Safari 的 PIDPATHINFO 成功，紧接着只查 ATTR_CMN_FULLPATH 却遇到 EACCES。仅当守护进程已验签且应用了原版沙箱，并成功查询过目标进程路径时，重新核对存活身份、审计版本、签名标识、固定 CDHash、路径与 MCM 类 1 包信息，返回原有规范路径。不给客体文件描述符，其他属性与私有目录继续走原检查。
低频观测增加只写临时文件导入结果、WebKit 主目录类别、隐私扩展操作及看门狗事件类别，不写入授权凭据和原因原文。原版签名、三个应用的路径及错误 PID、过期版本、错签名等反例、171 项回归和 x64 构建均通过。

## 2026-12-30 04:53:45 UTC+08:00 · 补齐设置子页资源并记录第 228 轮交互结果

本轮复用 220 数据，运行 1178 秒，离线，时钟除数 6，backboardd 软件合成，保留应用 GPU，关闭全量 trace。约 345 秒时主屏五个图标已显示，黑壁纸、两块白色小组件仍在。宿主进程均值 98.34、峰值 110，整机 CPU 均值 70.74%，宿主私有工作集均值 6.95 GiB、峰值 8.55 GiB，提交峰值 18.17 GiB，整机最低可用 8.21 GiB。手动关闭窗口，运行时返回 0，自动验收返回 1。截图及采样保存在 build/merged228。电话拨号盘无输入回显，scene-update 超时。照片 scene-create 超时，assetsd 在 _abortWithMigrationFailureReasonEACCES 中断。WebContent 与 Networking 均通过 Safari 容器检查，Safari 显示收藏夹后异常退出。小组件 10 次写句柄导入成功，但没有持久化时间线。设置可滑动和返回，辅助功能页空白，未复测壁纸库。

按缺失的设置入口补齐 12 个 PreferenceBundles、通知教程子目录及 AccessibilitySettingsUI，保留原签名。D27AP 24C69 本地固件提取 188 个文件，其中 186 个新增到隔离测试根，逐字节校验一致。BluetoothSettings 及 AccessibilitySettingsUI 的代码路径经原版 dyld 缓存索引核实。清单与启动离线回归 168+1+2 项通过，未为此单独冷启动，子页实际显示待验证。

## 2026-12-30 05:01:39 UTC+08:00 · 保留 NTFS 普通重命名后的客体属主及扩展属性

从第 227 轮 PosterBoard 更新 ProviderInfo.plist 后移除备份属性返回 EACCES 反查。228 数据卷上 9 个 ProviderInfo.plist、46 个偏好文件的当前文件 ID 能找到记录，但创建时间已不匹配。NTFS 名称隧道可让新文件继承旧目标的创建时间。BootMemory 使用完整文件 ID 与创建时间联合查找，因此不能只按 ID 推断属主，也不能给遗留文件重新分配权限。

在一次普通重命名的提交阶段持有共享文件锁，通过已固定的源句柄比较并恢复创建时间，沿用事务交换的身份校验。并发打开已有文件时进入同一锁后复查创建时间。保留路径校验、目录权限、单次内核重命名及旧目标描述符语义。覆盖直接替换和先删除后排他移入，检查其他用户读权限、备份扩展属性和身份。修复前 native_memory 在跨用户拒读断言失败，修复后通过，mutations 通过，宿主构建成功（已有 imeCaret 初始化警告）。未追认历史属主，未修改客体内容。

## 2026-12-30 05:23:58 UTC+08:00 · 映射图库建库标记及 Chrono 图标的原版文件名

第 229 轮复用 220 数据、离线、CPU 合成与应用 GPU 分离，时钟除数 6，完整跟踪。首帧 344.297 秒，约 350 秒看到主屏，图标陆续加载，最终五个图标完整。约 1185 秒样本中宿主均值 93.23 个、峰值 112，整机 CPU 平均 67.69%，私有工作集均值 6.64 GiB、峰值 7.95 GiB，提交峰值 17.06 GiB，最低可用 7.96 GiB。面板、目标映像和脚本退出码通过，人工验收未通过。截图在 build/merged229，日志在 build/phase5a-all-229。本轮仅含 cc5d742 及以前的修改。9 个本轮被替换的 ProviderInfo.plist 文件 ID、创建时间及 mobile 属主均匹配，另有 5 个未跟踪的历史文件。辅助功能页有内容但显示本地化键。添加壁纸能打开并关闭，等待约 190 秒无可选壁纸，poster 表仍为空。小组件白块，已看到临时文件写入和读取，未落入持久化目录。

assetsd 两次在创建 CreateDatabase_20261229-130303-08:00 同类标记时因冒号被拒，随后在 _abortWithMigrationFailureReasonEACCES 中断。chronod 也因图标的带长度前缀及双冒号文件名被拒。仅在两个对应缓存目录的叶子名匹配规定格式时，使用保留的 SC 前缀和私用字符编码，枚举还原，拒绝错误长度、直接访问内部名、8.3 别名及附加数据流。覆盖临时文件改名、枚举和回读。原生内存和目录测试、宿主构建及 171 项离线回归通过。本次文件名修复尚未整机验证。

## 2026-12-30 05:26:43 UTC+08:00 · 支持系统功能配置读取所需的私有 MAP_NOCACHE 映射

第 229 轮 SpringBoard、设置、照片与 chronod 打开 eligibility.plist 后以 0x40402 请求只读映射时返回 EINVAL。按本地 XNU bsd/sys/mman.h 核实 0x0400 为 MAP_NOCACHE。对于普通私有文件映射，按现有立即读取路径复制数据，不保留延迟读取视图，不变更系统的功能配置或 Windows 缓存设置。继续拒绝此标志与共享或匿名映射组合，保留文件描述符、可执行性、偏移、EOF 和权限校验。新增测试核对关闭 fd 后读取、页尾清零及错误组合，原生内存测试及宿主构建通过（已有 imeCaret 警告），未单独冷启动。

## 2026-12-30 05:33:26 UTC+08:00 · 保存 Chrono 图标与小组件归档的扩展属性

第 229 轮 chronod 读取多份扩展归档后，每次在 63 字节 setxattr 收到 ENOTSUP，随后删除临时文件。按本机 24C69 的 ChronoKit、ChronoServices 字符串目录，给十个归档和图标键分配固定索引。继续校验平台签名、chronod 程序路径、已知属主及读写参数，沿用不透明属性池与文件身份。跟踪模式输出过滤控制符后的属性名以核实实际访问，不输出属性值，不改变数据保护等级。

元数据加载兼容 v2、v3，在有 Chrono 属性时才保存 v4。测试涵盖跨进程回读、各版本非法索引、v3 载入后不同文件同时存在壁纸及 Chrono 键，以及删除最后一项后回写 v3。原生测试与 171 项离线检查通过，宿主编译成功，仍有四条已有的 imeCaret 警告。小组件画面需在下一次合并验证时核实。

## 2026-12-30 05:54:11 UTC+08:00 · 补齐 Safari 自动填充和书签资源并记录第 230 轮

复用 220 数据卷、离线、时钟除数 6、CPU 合成和应用 Metal 分开，1200 秒上限，约 1184 秒采样。build/phase5a-all-230/phase5a.json 记录首帧 337.765 秒，约 345 秒可见五个应用图标。宿主进程均值 101.84、峰值 117，整机 CPU 平均 67.02%，宿主私有工作集均值 6.81 GiB、峰值 8.03 GiB、提交峰值 18.70 GiB，最低可用 8.01 GiB。关闭窗口退出码 0，面板与映像检查通过，人工验收未通过。截图与采样位于 build/merged230。

chronod 的 63 字节 ArchiveFilePromise_ReloadDate 与 WidgetCacheManager_BuildVersion 均写入成功，插件容器产生 22 份包含占位内容的归档。两个小组件仍白块，壁纸仍黑。HEIC 缓存临时文件为零字节，双平面 xf20 及 420f 的 IOSurface 创建被拒。assetsd 成功建立 CreateDatabase 标记与 Photos.sqlite，之后等待 datamigrator，后者受第 5 类启动约束限制，照片因 scene-create 超时终止。电话出现数字键，点击 5 后没有输入，未拨出。主线程所等工作队列的持有者在等 identityservicesd，后者在申请配置 CPU 配额的工作循环失败后反复于 libdispatch 0x1af70e744 异常。电话最终因 scene-update 超时。文件属主表满，39 个 worker 日志共 526 次 errno 1c，需单独解决。

Safari 可切换到书签，部分标题缺翻译，顶部短暂出现绿色条纹。输入界面加载时异常退出，完整栈落在 AutoFillUI 0x1de795c40，原库通过 pathForResource:ofType: 查找 ABAutoCompleteMappings.plist 后读取，当前根内缺失。扩展原有 D27AP 24C69 服务提取清单，加入 AutoFillUI 及 SafariServices、SafariShared、SafariFoundation、WebBookmarks 的资源。21 项工具测试通过。退出后从同版 OS 与 SystemOS 核对各 Info.plist 和原有文件，向本地测试根只补 20 个缺失文件共 820377 字节，回读 39 项全匹配。未另做冷启动，尚未验证界面修复。

## 2026-12-30 06:01:25 UTC+08:00 · 文件属主表满时按文件身份回收已失效的记录

第 230 轮持续运行后 8192 个文件属主槽位用满，电话和其他服务在磁盘仍有可用空间时收到 ENOSPC。只读核对该卷，7171 个文件 ID 和创建时间仍匹配，另有 1021 个 ID 在 NTFS 查询时返回错误 87。实际创建、持有、删除、关闭实验确认 POSIX 删除后未关闭的句柄仍可经 ID 打开，最后关闭后才返回 87。

在需要新属主槽位且已满时，持有 FileLock，从近期记录起检查同卷身份，先按目录的有效 ID 验证查询能力，仅在 NTFS 将错误 87 用作失效证据。保留瞬时失败和跨卷记录。一次至多释放 128 条，归还失效文件的不透明属性槽，随活记录迁移关联索引，重建哈希链并标记持久化状态。保持槽位上限、正常创建路径、权限校验和无可回收记录时的 ENOSPC。最坏情况下仍需在锁内检查满表。

新增独立卷测试先复现建目录失败，修复后覆盖 POSIX 删除但仍打开、旧文件描述符的客体模式、最后关闭后可重用、移动条目的 UID、GID 及 Chrono 属性和无可回收项时不创建文件。宿主构建与原生回归通过（已有 imeCaret 警告）。使用第 230 轮实卷快照在独立进程内存中回收 128 条，单次耗时 12808 微秒，和启动时清理的结果逐项比对 7171 条有效身份、权限、ACL、备份属性及 544 个关联属性均保留，持久化文件哈希不变。本修复未再冷启动。

## 2026-12-30 06:13:19 UTC+08:00 · 按显式工作循环的 CPU 限额调度绑定线程

第 230 轮电话拨号盘未响应时，多条工作线程等候同一工作循环，持有者等候 identityservicesd。该服务三次在 libdispatch 同一位置退出，均曾在优先级 56、策略 2、flags 7 的工作循环注册收到 ENOTSUP。新增 ARM64 回归在原宿主上返回 29，复现合法注册失败。尚不能据此断定电话恢复。

按 XNU bsd/pthread/pthread_workqueue.c 的 workq_thread_reset_cpupercent 处理百分比及以秒计的补充周期。按绑定保存限额，按客体时钟换算周期。只有带限额的线程在执行片段边界用 GetThreadTimes 统计宿主执行线程 CPU，耗尽后保留上下文，跳过该线程并把下次补充纳入原有事件等待。返回线程池后移除限额。保留现有优先级提示、挂起和回执语义，未知选项继续拒绝。精度受宿主线程记账粒度和时间片长度影响。

主宿主、原生回归和使用本地依赖重建的 WSM 探针通过。两执行器 ARM64 workqueue 用例及独立 1% / 1 秒忙循环探针均通过，后者检查忙线程跨周期暂停且其他线程的 220 ms 等待仍可唤醒。主执行器工作间隔与初始线程退出回归也通过。未冷启动。

## 2026-12-30 06:19:36 UTC+08:00 · 支持 CMPhoto 使用的私有双平面 IOSurface

第 230 轮 chronod 的图标缓存写入多次在创建 xf20、420f 时返回 kIOReturnBadArgument。使用同版固件的 ImageIO 生成 128×96 位图并请求 HEIC，在独立进程中复现 CMPhoto 的 628 字节参数。按 IOSurfaceClient 的实际平面访问器核对描述符。支持两种全范围 4:2:0 连续布局的六字段平面字典、跨平面键和数字引用。检查平面尺寸、偏移、行距、元素宽度、总大小、引用类型及嵌套结束位。分配及增加引用前校验回复容量。仅双平面返回 0x1b8 字节，单平面仍为 0x120。双平面保持进程私有，不可作共享段、GPU 附件或面板帧。

MIG 端口回归覆盖缺少容量、重查、重复字段、损坏布局及最后引用释放。原版 IOSurface 的 ARM64 测试实际分配 BGRA、420f 及 xf20，核对两个平面地址和各字段，写末字节后重新加锁读回，退出 0。主宿主构建通过，仍有已有的 imeCaret 警告。171 项离线检查通过。

单独的 ImageIO 探针在分配、锁定和解锁时返回成功，但 CGImageDestinationFinalize 仍失败。带有不同组件描述和头部空间的 CoreVideo 布局仍未支持。不能据此判定 HEIC 缓存或小组件已恢复。未冷启动。

## 2026-12-30 06:42:05 UTC+08:00 · 补齐电话联系人建议配置和模型并记录第 231 轮

复用 220 数据卷，离线、时钟除数 6、backboardd 软件合成、应用 Metal，1200 秒上限。build/phase5a-all-231/phase5a.json 记录首帧 324.766 秒。build/merged231 下的采样约 1188 秒，宿主数均值 99.72 峰值 116，整机 CPU 平均 57.78%，宿主私有工作集合计平均 7.05 GiB 峰值 8.51 GiB，提交峰值 18.63 GiB，最低可用 7.99 GiB。手动关闭，运行时退出 0，映像与面板检查通过，人工交互未达标。图标逐个加载，电话退出回到主屏时五个图标齐全，仍是黑壁纸和两块白色小组件。未再观察到 errno 1c。chronod 的 36 次 CMPhoto 双平面请求均成功，但随后 36 次 CoreVideo 布局申请均失败。

identityservicesd 的限额工作循环 90% / 50 秒注册成功，未重现原 libdispatch 崩溃。电话出现拨号盘，点击 5 未显示号码，PID 209 线程 5 在 CallsAppServices 调用 PeopleSuggester 时 SIGTRAP。Safari 读取新增 ABAutoCompleteMappings.plist，能显示书签、搜索和原版屏幕键盘，宿主输入和点击软键未显示文字，回主屏后 PID 260 触发 scene-update 看门狗。旧书签库中标题已经是 IPHONE_USER_GUIDE_TITLE，未编辑数据库。备忘录能显示欢迎页图文，滚动后仍无可见继续按钮。未测试 HTTPS、保存笔记、设置或照片交互。

在本轮结束后，独立 ARM64 程序调用原版 _PSConfig defaultConfig，复现电话相同的 0x18959fa54、0x1bb08cc78 调用栈。将 PeopleSuggester 加到固件资源目录清单。用同版 D27AP 24C69 OS 验证本地测试根的 Info.plist、CodeResources，仅补齐缺失的 76 项共 4102494 字节，78 项逐一回读一致。原探针读取 Default、MessagesPinning、ContactEmbedding 和 vocab 后重复获取配置成功，退出 0。日志见 build/merged231/phone-before.log 和 phone-after.log。22 项提取工具测试通过。尚未在修复后复测拨号输入或删除。

## 2026-12-30 06:47:30 UTC+08:00 · 保留 CoreVideo 图标缓冲区的头部、行填充和分量元数据

第 231 轮 chronod 的 36 个后续请求为 84×84 的 CoreVideo 表面。以同版原始框架创建带 IOSurfacePurgeWhenNotInUse 的 CVPixelBuffer，得到与整机日志一致的 1140 和 1148 字节参数。原宿主创建失败。仅实现平面值时还有一次失败，定位到 NonPurgeable 对前一个布尔对象的引用。

区分六字段 CMPhoto 和十二字段 CoreVideo 请求。检查有界对象引用、分量顺序与位深、4:2:0 子采样、整块与各平面行距、像素高度、分配的行数和总长度。私有条目保存实际的 512 字节头部、行距和亮度平面长度，允许可见 84 行和分配 88 行不同。双平面仍不进入跨任务共享、面板或 GPU 路径。可回收提示不主动丢弃内容。

加入原版 CoreVideo 的 ARM64 用例，验证 420f 和 xf20 两种缓冲区的创建、访问器、亮度和色度末像素写入、重新加锁读回及释放。与两种 CMPhoto 布局和 BGRA 共五次创建均成功，退出 0。端口与异常边界回归、171 项离线检查、主宿主构建通过，仍有已有的 imeCaret 警告。独立 ImageIO 写 HEIC 仍在 CGImageDestinationFinalize 返回失败，不等同于 chronod 全链路通过。未追加冷启动。

## 2026-12-30 06:56:26 UTC+08:00 · 保存 cloudd 本地数据库的 UUID 扩展属性

第 231 轮 cloudd 反复创建本地 db，在设置 CKSQLiteDatabaseUUID 时返回 ENOTSUP，删除文件后触发同一异常。将这个固定 16 字节的属性放入已有的有界池，仅允许平台签名的原路径 cloudd 对系统数据卷普通文件增删，沿用文件权限、文件身份和锁。未更改云账号或网络配置。

有该属性时写 v5，移除后按其余数据选用最低版本。原生测试覆盖真实扩展属性调用、权限、长度、共享读取、槽位回收、旧版兼容和损坏记录。只读核对第 231 轮数据卷，7064 条有效文件身份和 544 项关联属性一致，原文件哈希未变。原生内存测试、171 项离线检查、主宿主构建通过，仍有原有 imeCaret 警告。未再冷启动，尚未验证 cloudd 生命周期或应用交互。

## 2026-12-30 07:04:09 UTC+08:00 · 让原版壁纸服务正确解析系统卷的固定链接

第 231 轮 PosterBoard 创建 CollectionsPoster 临时目录后，原版 realpath 用 FSOPT_NOFOLLOW 和 0x2b 逐级查询 /var/...，没有 readlink。核对 24C69 PosterFoundation，PFSandboxExtendedURL 要求 /var 和 /etc 的规范路径带 /private 前缀。此前 getattrlist 把链接当成目标目录，导致校验失败。

沿用现有固定别名表和挂载、路径限制。系统数据卷下的 lstat、fstatat 和不跟随链接的 getattrlist 对同一别名提供一致的链接标识、类型、长度和原路径。普通查询、尾部斜线及中间分量仍跟随目标。未开放 Windows 链接，未更改进程审计或沙箱授权。

在 build/p2 使用独立 ARM64 临时测试宿主，仅给 Files 挂载隔离的 linkvar。原版 realpath 检查 /var/mobile/Library 和 /etc/passwd，由退出 9 变成 0。直接调用原版 PFSandboxExtendedURL 的 _canonicalSandboxExtensionPathForURL:error:，同一路径从报错变为准确返回 /private/var/mobile/Library，退出 0，见 pf232-0.log 和 pf232-1.log。原生内存回归和 171 项离线测试通过，主宿主构建保留已有四条 imeCaret 警告。未追加冷启动，临时目录授权、壁纸入库与主屏显示仍待验证。

## 2026-12-30 07:09:42 UTC+08:00 · 为已验证的壁纸扩展传递临时目录凭据

在隔离 ARM64 探针中调用原版 PFSandboxExtendedURL 的初始化与签发方法。规范路径校验成功后到达 Sandbox 操作 5，原宿主返回 ENOSYS（build/p2/pfissue232-1.log）。核对 24C69 的参数与第 231 轮九个实际目录名称。

新增独立的 64 槽会话内一次性凭据。仅允许 mobile 下的平台签名 PosterBoard 对已从真实 IPC 观察到的同代壁纸扩展发放。核验目标程序路径、签名标识、固定 CDHash、PID、审计版本、指定临时目录格式及 mobile 属主。接收时按当前进程重新验证并比较卷、文件 ID 和创建时间。释放与 TCC 共用进程内句柄序号，凭据分开保存。回收已退出的壁纸提供程序时尝试清理未使用凭据。不会由凭据更改文件访问权限或接受任意路径。

主宿主编译通过，仍有已有四条 imeCaret 警告。171 项离线检查和原生测试通过。覆盖错误签名、路径、目标、审计版本、目录身份、重放、释放和已退出提供程序。接收和释放经真实系统调用入口测试，签发到跨进程接收及最终壁纸显示仍需整机验证。

## 2026-12-30 07:33:01 UTC+08:00 · 记录第 232 轮并补齐壁纸回收目录及两套 Metal 资源

第 232 轮运行 1c79e4f，沿用 220 数据卷，离线、时钟除数 6、应用 GPU 和 backboardd 软件合成，1200 秒上限，约 1190 秒手动关闭，退出 0。build/phase5a-all-232/phase5a.json 首帧 358.734 秒。宿主平均 98.30 峰值 111，整机 CPU 平均 51.17%，宿主私有工作集平均 6.38 GiB 峰值 7.94 GiB，提交峰值 18.54 GiB，最低可用 8.49 GiB。第 1050 到 1180 秒主屏无操作，整机 CPU 平均 36.02%，宿主私有工作集合计平均 6.69 GiB。采样是整机 CPU，不代表全部归属 iNT。cloudd 写入 UUID 成功，cloudd 和 sharingd 均只启动一次。chronod 72 次表面创建成功。

build/merged232 下 home-initial 和 home-final 均看到五款图标、黑底和两个白色小组件。电话 PID 200 触摸 5 后显示号码，宿主退格未见变化，点右下方删除位置后号码清空，上滑回到主屏。删除按钮图案缺失、延迟明显。未拨号。备忘录 PID 259 欢迎页继续区域可点但无图形，选择暂不开启 iCloud 后出现本地列表，点击新建后 PaperKit 设置空的 paint_kernel 计算函数触发 Metal 断言。照片 PID 318 的 Tungsten 报找不到默认 Metal 库。未复测设置和 Safari。

本轮结束后处理两处有直接证据的缺口。九个提供程序的 temp 目录凭据各签发并接收一次，随后的同名 trash 目录请求均失败，poster 表零行。只补齐相同限定下的 trash 子目录，校验和独立句柄释放测试通过。提取清单加入 PencilKit 和 Tungsten。在隔离目录核对两套固件资源，向本地测试根新增 79 个文件共 21162440 字节，83 个文件全部与 24C69 OS 相同。原版后端可读两个库，识别 paint_kernel 为 kernel，未知函数返回空。独立 ARM64 客户端成功打开两个库，此后因缺少 supportsVertexAmplificationCount: 退出，继续跟踪。主宿主构建、原生内存、171 项离线和 23 项提取测试通过，仍有原有 imeCaret 警告。上述补齐未再冷启动。

## 2026-12-30 07:35:40 UTC+08:00 · 让系统 Metal 插件通过图形后端加载框架默认库

补齐 PencilKit 和 Tungsten 后，在独立 ARM64 客户端中复现固件 _MTLDevice 默认库调用。原实现尝试走 MTLCompilerService，设备缺少 supportsVertexAmplificationCount: 时抛异常。加入单视图能力查询后仍取不到 paint_kernel。系统插件现在通过 NSBundle 解析 default.metallib 并交给原有 URL 和库数据检查，缺少资源时返回 MTLLibraryErrorDomain 6。没有修改原始库或替换计算结果。

普通 ARM64 插件重新编译 present.c 后链接成功。arm64e 插件构建和加载测试通过，新增 0、1、2 的视图数量检查和缺库错误测试。独立 ARM64 程序通过固件 Metal 依次打开两套库、用原版 MTLFunctionConstantValues 特化 paint_kernel、确认其类型为 3、设置 MTLComputePipelineDescriptor 并读回相同函数，退出 0，见 build/merged232/pencil-final.log。进一步创建计算管线仍返回空，后端未实现该计算执行。未再冷启动，未确认备忘录编辑页和照片图库可用。

## 2026-12-30 07:40:26 UTC+08:00 · 让 Metal 计算函数创建真实 Vulkan 管线状态

第 232 轮后原版 PencilKit 已可取到 paint_kernel，但设备创建管线仍为空。使用已有的函数对象和同一客户端的管线请求，把只有内核函数且无渲染描述数据的创建送到 reims-vgpu 的计算管线接口，等待 finish 成功后才返回状态。按后端查询执行宽度、最大线程数、静态线程组内存。拒绝过期或错误类型的对象、非默认反射选项、间接命令和未支持的线程上限。

Rust 锁定依赖离线构建通过，保留链接器提示。普通 ARM64、arm64e 插件构建和加载回归通过。独立原版 ARM64 程序用 24C69 的默认库和函数常量创建 paint_kernel 管线并读取能力，退出 0，见 build/p2/compute233/pencil-final.log。桥接层实测返回 1024、32、0，未特化函数被拒。后端提示浮点精度可能有差异。3 项 GPU 回归通过，含管线生存期、释放、错误句柄和原有渲染。尚未验证调度、写回与应用编辑页。未冷启动。

## 2026-12-30 07:46:30 UTC+08:00 · 为图形通道增加有界的 Metal 计算调度与写回

延续备忘录和照片的计算管线工作。独立应用和系统共享图形通道使用同一条同步命令，先排空已有渲染批次，再按真实管线访问掩码验证缓冲区、二维纹理和线程组内存。复用客户端队列与既有传输区，单次数据限制 64 MiB，拒绝重复、越界和缺失绑定。只在命令完成后回传可写槽，纹理读回剔除行对齐填充。

Windows 宿主 O2 编译通过，仍有 4 个既有 imeCaret 初始化警告。离线 Rust release 和 4 项 GPU 测试通过，覆盖 add_one、tg_reverse、tex_write 三个实算内核、无效请求和原有渲染回归。未冷启动，尚需对接客体编码器。

## 2026-12-30 07:51:04 UTC+08:00 · 让 ARM64 Metal 串行计算编码器按顺序提交资源并读回结果

为系统和独立应用插件实现直接线程与线程组调度。在记录时保存管线、内联数据和各槽位引用，在提交时读实际资源，按已有 blit 锁顺序同步。支持缓冲区偏移、线程组内存、单层二维纹理及 IOSurface 同步。拒绝缺失绑定、无法保真的可写别名、借用内存写入等情形，未实现间接调度或并发编码。每次调度仍需同步暂存。

PencilKit 的默认特化 paint_kernel 反射显示读取或写入 0、1、2 号缓冲区，仅 2 号有写入。系统 arm64e 和独立 ARM64 插件都跑过两次串联的加法调度，核对内联快照、偏移保护字和连续结果，另验证六个纹理像素和缺输入的失败状态。见 build/p2/compute233/sys.log 与 pencil-final.log。5 项 GPU 测试和 171 项离线测试通过。尚未执行真实应用的画笔数据，也未据此认定备忘录、照片达标。未冷启动。

## 2026-12-30 08:00:15 UTC+08:00 · 恢复 QuartzCore 的两段亮度计算并共享同一缓冲区的不同偏移

回查 226 轮 backboardd 在 0x1843d82cc 写空地址。调用栈 0x1844196c8 经过已禁用亮度计算和 tile 路径的渲染回退。24C69 实际通过短版描述符入口和指定层级的纹理视图调用 compute_average_luma、compute_sum_luma。新增这两个接口，支持读取单个 2D mip，父纹理保留至视图释放。同一缓冲区的多个绑定只上传一次，偏移在后端绑定，按合并后的写入标记读回，检查无效引用及越界。仅撤销 backboardd 默认注入的 CA_DISABLE_LUMA_COMPUTE，继续尊重外部显式选项。

使用原版 QuartzCore 库探测两段管线，黑、灰、白输入的 RGB 各通道累计值分别为 0、4112.063 和 8192，像素计数均为 8192。系统插件独立 ARM64 客户端读取 512×64 图像的第 1 级，复用同一分配的 0、32、48 字节偏移，核对三组结果，退出 0，见 build/p2/compute233/lumaprobe-final.log。普通与系统插件回归、签名与环境覆盖、5 项 GPU 和 171 项离线检查通过。主宿主保留 4 个既有 imeCaret 警告。仍需整机验证合成与前后台切换。

## 2026-12-30 08:22:15 UTC+08:00 · 记录第 233 轮并使不兼容的设备管线库返回原生错误

第 233 轮以 a4605bf 和固定副本运行，D27AP 24C69、复用 220 数据卷、时钟除数 6、离线、GPU 合成、RB_DISABLE_GPU=1，观察上限 1200 秒。见 build/phase5a-all-233/phase5a.json、build/merged233/host.jsonl 与同目录截图。首帧 320.922 秒。取约 1190 秒连续宿主样本，排除运行结束后离线探针，进程平均 96.35 个峰值 111 个，整机 CPU 均值 54.90%，宿主私有工作集合计均值 6.18 GiB 峰值 7.79 GiB，提交峰值 18.16 GiB，整机最低可用 7.98 GiB。1080 到 1180 秒主屏无操作，整机 CPU 均值 33.81%，宿主私有工作集均值 6.64 GiB。手动关窗，退出 0。首帧和映像检查通过，未通过完整交互验收。

SpringBoard 27 与 backboardd 30 各启动一次，未再出现以往返回主屏时的空写。五个图标从占位逐步恢复，黑底、两个白块仍在。10 份目录凭据全部被接收，PosterBoard 的 poster 表仍为空。合成反复请求 494×494 半浮点目标，512×512 备用目标同样不支持。照片 221 成功加载 Tungsten 并显示含 Continue 的欢迎界面，触摸后主线程等锁，返回时 scene-update 看门狗终止。电话 278 输入 5 和 9 显示 59，点不可见的删除区域后号码整段消失，拨号键绘制有缺损，未拨号。设置 314 首页可见，进入通用时找不到 GeneralSettingsUI.framework，触发 0x1001295e0 陷阱。未测 Safari 联网。

备忘录 197 列表显示上一轮新建的空笔记。新建时 PaperKit 调用 newPipelineLibraryWithFilePath:error:，固件 Metal 在 0x1a5ae53c8 解引用空 targetDeviceInfo。系统插件现在对不兼容的 Apple 专用管线缓存返回与固件缓存打不开时一致的 MTLLibraryErrorDomain 6，允许调用者加载默认库。未假造 Apple 设备信息。arm64e 插件回归和独立 ARM64 程序通过，使用真实 PencilKit_iOS.pipelinelib 路径验证有、无 error 输出参数两种调用，之后从默认库创建画笔管线成功，见 build/p2/compute233/pipeline-final.log。修复在本轮测试副本之外，尚未验证编辑页。

## 2026-12-30 08:23:24 UTC+08:00 · 补全设置子页面按路径加载的嵌套框架资源

第 233 轮设置主页可见，点通用时 /System/Library/PrivateFrameworks/Settings/GeneralSettingsUI.framework 的父目录和框架均不存在，随后 Preferences 在加载子页时触发 Swift 陷阱。将系统固件准备流程的资源范围扩展到 PrivateFrameworks/Settings 子树，继续执行同卷路径、重复和越界校验。该目录包含通用、显示与亮度、隐私、声音和 SettingsUIKitPrivate 五个框架。

使用本地 D27AP 24C69 OS 清单提取 419 个文件、70096928 字节，逐项核对后仅向隔离测试根新增缺失项，未覆盖已存在文件。24 项资源测试通过。独立 ARM64 客户端用原版 NSBundle 获取了 GeneralSettingsUI 的 Assets.car 和 ModelNames.loctable，退出 0，见 build/p2/compute233/settings-final.log。未再冷启动，尚未确认点击通用后的界面。

## 2026-12-30 08:28:35 UTC+08:00 · 支持合成器的 RGBA16Float 离屏渲染与无损读回

第 233 轮 backboardd 反复申请格式 115 的 494×494 和 512×512 离屏颜色目标。让 Metal 客户端、管线和 Rust 后端接受该格式，按每像素两个 32 位字传输并校验原始宽高、格式和通道容量。继续限制直接显示输出，未扩展半浮点 IOSurface，保留现有 RenderBox 配置。

实测 6 项 GPU 测试通过。ARM64 客户端在 494×494 目标绘制三角形再 blit，逐像素核对 1.5、-0.25、0.125、0.5 四个分量。QuartzCore 亮度探针和 171 项离线回归通过。仅验证绘制路径，尚无新整机画面证明小组件已恢复。

## 2026-12-30 08:33:23 UTC+08:00 · 补齐已通信系统进程的 BSD 信息与路径查询

第 233 轮照片对 com.apple.kvsd 的两条同步调用到结束都未收到答复，syncdefaultsd 共 13 次因 CloudKit SIGTRAP 退出。cloudd 已能核验其签名，仍在处理请求时多次对活跃 PID 的 PROC_PIDTBSDINFO 和 PROC_PIDPATHINFO 得到 ESRCH。

沿用系统进程 IPC 验证并发布与自身查询同源的 136 字节 BSD 快照，普通 proc_info 只读取已收过消息且仍存活的同一审计版本。非 root 还须匹配 UID 和 GID。缺少开始时间不妨碍签名和路径发布。快照反映映像发布时的进程组，不追踪后来的 setsid。没有更改账号、云端服务或回复内容。

签名和三款系统应用验证、IPC 端口回归、171 项离线检查及 x64 构建通过，保留原 imeCaret 警告。覆盖错误版本、PID、身份、短缓冲、无有效快照和写出失败。未以此推断 CloudKit 或照片交互已恢复。

## 2026-12-30 08:37:48 UTC+08:00 · 让系统直接子进程查询启动它的 PID 1 客体记录

第 233 轮 PosterBoard 的同步电源日志请求停在 PerfPowerServices，后者有 14 条未完成的同步请求指向 PerfPowerServicesExtended。扩展读到并移除启动标志后仍然休眠退出。24C69 的 PowerlogCore 在 allowRun 中以 getppid 与 KERN_PROC_PID 读取父进程名，原实现对非自身 PID 返回空记录。

直接复用自身查询生成的 648 字节客体 kinfo_proc，随启动参数传给 PID 1 的直接系统子进程，跨 exec 保留。未修改 Powerlog 的模式、偏好、启动标志或判断。仅扩展这一种父子关系，父进程记录不可用时仍允许启动。

原生内存测试验证大小预估、短缓冲、实际记录、自身和其他 PID 隔离、无记录和非运行状态。171 项离线检查与 x64 编译通过，仍有原有 imeCaret 警告。实际电源日志响应和壁纸生成需由整机确认。

## 2026-12-30 09:03:06 UTC+08:00 · 记录第 234 轮并恢复受管偏好目录的原版链接

第 234 轮固定副本 111dfae，沿用第 233 轮离线 D27AP 24C69、复用 220 数据卷、时钟除数 6、GPU 合成、RB_DISABLE_GPU=1、1200 秒上限。运行 1189.460 秒，手动关窗退出 0，无残留。build/phase5a-all-234/phase5a.json 确认首帧 329.735 秒、映像和面板输出，operable 仍为 false。build/merged234/host.jsonl 按前 1190 秒采样，排除关窗后的进程清理。宿主平均 97 个峰值 113，整机 CPU 平均 61.58% 峰值 100%，宿主私有工作集合计平均 6.52 GiB 峰值 8.17 GiB，提交峰值 18.32 GiB，最低可用 8.00 GiB。1080 至 1180 秒主屏无操作，整机 CPU 平均 32.53%，宿主私有工作集平均 6.26 GiB。按 Windows PID 与创建时间匹配相邻样本，累计宿主 CPU 时间增量占系统总 CPU 时间约 40.64%，无操作段约 19.12%。未采到的短命进程和退出前尾段会漏计，未计入其他进程。

build/merged234 中 home-initial.jpg 和 home-final.jpg 可见初期四个灰块最终转为五个图标，Dock 切换时出现短暂条纹。壁纸仍黑，两个小组件白块。SpringBoard、backboardd、syncdefaultsd 各启动一次。合成器有 17 次 494×494 半浮点离屏记录。8 个壁纸提供者消费 16 个凭据，CollectionsPoster 也拿到了，但 PFTemporaryDirectory 目录交换报 ENOTSUP，退出后只读副本中 poster 表仍为零行。

settings-general.jpg 显示通用页，列表图标仍灰，点关于本机后等待 configd。notes-loaded.jpg 和 notes-editor.jpg 确认读到两条空白旧测试记录并进入新建页，键盘未输入文字。照片首次创建界面超时，之后再点未见第二个进程，F8 返回主屏。看门狗记录照片 scene-create、设置及备忘录 scene-update 超时。未完成交互验收。

PerfPowerServices 共启动 13 次，每次五次打开受管偏好目录返回 ENOENT，均在 PLKQueue 设置监听时中止。用本机 IPSW 的 OS 卷核实 Library/Managed Preferences 为目录，其 mobile 子项是指向 ../../private/var/Managed Preferences/mobile 的符号链接。将精确路径加入系统卷固定别名表，仅在有数据卷时启用，保留原 readlink 文本，沿用目标目录权限。未生成偏好内容，未改动测试数据卷。

本轮关窗后验证新版原生测试，覆盖无跟随状态、readlink、以标准描述符就位后的 O_EVTONLY 打开以及同一设备和 inode。首次测试的隔离进程未预占标准描述符，实际成功返回 0，修正测试环境后返回 3。171 项离线检查和 x64 构建通过，仍有原有 imeCaret 警告。该别名未纳入本轮固定副本，尚无新的整机结论。

## 2026-12-30 09:08:39 UTC+08:00 · 在系统数据卷支持同父目录的原子目录交换

复查 234 轮，8 个壁纸提供者在用新目录替换 PFTemporaryDirectory 时均遇到 renameatx_np(RENAME_SWAP) 返回 ENOTSUP。离线用本机 NTFS 进行两次交换，确认已有 TxF 路径也能对包含子目录和文件的目录提交事务。

按固定句柄的实际类型选择事务打开方式，保持同父目录和同类型限制，创建权限区分 addDirectory 与 addFile。仍校验父目录删除权、所有者、文件身份、事务参与和创建时间。预先生成工作目录、描述符与路径缓存的更新，提交成功才应用。没有放宽不同卷、不同父目录或重解析点的限制，无事务时不执行分步替代。

原生内存测试通过，覆盖目录往返、旧目录描述符相对打开、身份和所有者模式保留、目标占用失败时路径不变、权限与类型拒绝、文件交换和临时名清理。第 234 轮的 PosterBoard 与 chronod 仍各有一条等待电源日志服务的同步请求。此处只验证存储操作，未追加冷启动或认定壁纸恢复。

## 2026-12-30 09:14:27 UTC+08:00 · 支持 App 类型系统服务的双状态内存限制并补齐中文键盘资源

第 234 轮 launchd 七次启动 /System/Library/TextInput/kbd，均因 additional-attributes 返回 ENOTSUP。对应的系统服务使用 App 调度类型、优先级 90、0x8008 标志、活跃 96 MiB 提示和非活跃 50 MiB 强制上限。沿用扩展已具备的双状态管理，仅接收初次启动、无额外安全及崩溃策略的 App 类型系统服务和两个正值。保留映像、身份、未知字段与其他服务检查。加入真实参数及错误类型、缺失上限、未知标志回归。

固件清单增加 TextInput_zh.bundle。已从本地 D27AP 24C69 OS 提取 50 个文件，共 76269 字节，逐文件核对后增量补入 build/home220/root，包含简体拼音布局及输入模式，不改用户偏好。离线探针确认 com.apple.kbd 属于约束 1，现有服务签名检查允许 PID 1 启动。签名和三款应用暂存、原生内存与等待、171 项 Python 检查及 x64 优化构建通过，构建仍有 4 条既有 imeCaret 初始化警告。键盘触摸、输入与保存需要界面复验。

## 2026-12-30 09:36:15 UTC+08:00 · 补齐通用设置里的键盘、语言与日期资源

第 235 轮原版 Preferences 进入通用页后能滚动并通过主屏往返。回弹时点进日期与时间，返回后再进入键盘页，两个页面均空白。PID 252 查找 DateAndTime.bundle 和 KeyboardSettingsBundle.bundle 均返回 ENOENT。用 24C69 OS 卷实查，KeyboardSettingsBundle.bundle 与 KeyboardSettings.bundle 是不同目录。将两者、InternationalSettings.bundle、DateAndTime.bundle 和四个 _CodeSignature 目录同时加入固件清单及非递归提取回归。没有改写快捷方式或偏好。

本轮关窗后才将上述 61 个原版文件共 6348461 字节补入 build/home220/root，按文件比对一致。171 项离线检查通过。新增页面能否加载及切换简体拼音尚待复验。

## 2026-12-30 09:37:42 UTC+08:00 · 实现 Darwin 最小编号描述符复制并验证原版 CoreFoundation 回调创建

第 235 轮 PerfPowerServices 打开受管偏好目录后创建 kqueue，fcntl(fd, 67, 3) 两次返回 EINVAL，CFFileDescriptorEnableCallBacks 读取空指针。chronod PID 46 也有 146 次同类失败。通过本地 sys/fcntl.h 和原版 ARM64 CoreFoundation 独立用例核实为 F_DUPFD_CLOEXEC。支持 F_DUPFD 和 F_DUPFD_CLOEXEC，从给定下限选取第一个空闲编号，沿用 dup 的文件描述共享和 GUARD_DUP 检查。仅在指定时给新描述符设置 close-on-exec，保留已有项，分别处理参数越界和无空位。

原生用例覆盖 kqueue 共享、源关闭、空洞重用、两种关闭标志行为、无效来源、保护与软限制。原版 CoreFoundation 独立用例在 7408399 创建失败退出 2，修复后从 3 得到副本 4 和 5，创建、启用、失效通过并退出 0。已纳入 tests/system/runloop.c，24C69 得到 runloop ok。原生内存与等待测试、171 项离线检查、x64 优化构建通过，原有 4 处 imeCaret 警告未改。没有额外冷启动，未验证系统服务后续事件投递。

## 2026-12-30 09:38:29 UTC+08:00 · 记录第 235 轮主屏、备忘录持久化与拨号盘实测

以 7408399 的固定二进制启动一次，沿用 D27AP 24C69、复用 220 数据卷、离线、GPU 合成、时钟除数 6、RB_DISABLE_GPU=1、1200 秒上限。build/phase5a-all-235/phase5a.json 记录首帧 322.453 秒，运行 1203.741 秒，预算超时退出 125，验证脚本退出 1，无残留宿主。映像、首帧与面板通过，自动 operable 和 settingsRoundTrip 均为 false。后续 96f24de 与 0dfb623 未包含在这次测试内。

build/merged235/host.jsonl 的前 1200 秒，宿主平均 98.81 个峰值 112，整机 CPU 平均 57.53% 峰值 100%，宿主私有工作集合计平均 7.01 GiB 峰值 8.43 GiB，提交峰值 19.22 GiB，最低可用 7.63 GiB。1080 至 1180 秒未再自动操作，电话在前台，整机 CPU 平均 20.56%，宿主私有工作集平均 7.83 GiB。按 PID 与创建时间匹配相邻样本，宿主累计 CPU 增量约占全机总 CPU 时间的 36.63%，末段 7.92%，漏计短命进程与未匹配区间。测试期间做过离线固件核对，整机数字包含其他程序。

截图在 build/merged235。home-initial.jpg 与 home-after-notes.jpg 均可见五个图标，主屏底色黑、两个小组件白块。SpringBoard、backboardd、chronod、PosterBoard 各启动一次。壁纸临时目录交换成功 7 次，AmbientPhotoFramePosterProvider 仍有一次 EACCES。关窗后数据库副本 poster 为 0 行，插件容器有 22 个时间线文件，chronod/icons 的 36 个文件全空。PerfPowerServices 拉起 18 次，原受管目录可以打开，随后遇到本轮后修复的描述符问题。

备忘录 PID 189 读到三条原测试记录。在第一条空白测试记录里点按软键盘得到 red，退格变 re，再输入 d，列表及同进程重开均为 red。NoteStore.sqlite 连同 WAL 复制后 quick_check 通过，标题 ZTITLE1 与解压正文各一条匹配。kbd PID 208 在 SafariCore 请求 sandbox_extension_consume 时空指针，后续 PID 225 启动。备忘录退出 SIGKILL 后再次点开黑屏，没有第二个进程。中文录入与重启读回未通过。

设置 PID 252 可进通用及滚动，F8 返回主屏并恢复原页，日期与键盘资源缺失时页面空白，列表图标灰、导航栏有条纹。电话 PID 320 显示拨号盘与白色听筒，点 5 和 9 显示 59，未拨号。工具检测到人工输入后停止操作，未验删除。电话 CONTACTS_TITLE 及备忘录 ON_MY_DEVICE_TY… 本地化待查。未复测照片和 Safari。

## 2026-12-30 09:47:23 UTC+08:00 · 支持原版壁纸扩展向 PosterBoard 回传只读描述目录

第 235 轮的 6 个壁纸扩展在回传描述目录时共 32 次调用 Sandbox 操作 5 被拒。CollectionsPoster 已写入 7565.iOS_17 文件和 userInfo，随后发出 852 字节回复，PosterBoard 没有读取该目录。根据同版 PosterFoundation 的 PFPosterPath 编码路径核对只读类型、规范路径标志与可选接收方审计版本。发出临时目录时绑定 PosterBoard 的 PID 与审计版本。只允许持有原临时目录句柄且签名、标识、固定 CDHash、身份匹配的提供程序，回传该目录直属的六位随机后缀描述目录。即使原版未指定接收方，也只允许原签名 PosterBoard 在同一代接收。核对卷、文件 ID、创建时间和 mobile 属主，凭据仅用一次，回收任一方时清理其待用凭据。未改变 VFS 权限。会话私有映射发生变化，所有宿主需使用同一构建。

原生回归通过，覆盖独立提供程序与接收进程的发行、接收、重复使用、错误目标和版本、越界、已释放父句柄、同名目录替换以及清理。真实签名及三款暂存应用验证、171 项离线检查、x64 优化构建通过。既有四处 imeCaret 警告保留。没有冷启动，尚未验证壁纸入库和显示。

## 2026-12-30 09:55:04 UTC+08:00 · 保留原版语言目录以恢复系统应用的自动本地化

第 235 轮电话的联系人标签显示 CONTACTS_TITLE。用原版 ARM64 CoreFoundation 读取同版 MobilePhone.app 的 General.loctable，指定 en 与 zh_CN 均返回正确译文，默认却选择 English 并显示 CONTACTS_TITLE、DIALER。APFS 核实固件保留 .lproj 空目录，用原版目录补全后自动选择 en，得到 Contacts、Keypad。没有覆写语言偏好和翻译。固件工具在目录模式与 -paths 逐表模式均保留同一父目录下真实的 .lproj 目录名，跳过链接、拒绝大小写冲突和不安全名称，不递归添加未选中的内容。电话清单补齐启动故事板、App Intents 元数据及三个扩展的签名目录。

重建 iNT/build/iuwp-firmware.exe。使用新空输出目录与 24C69 的 OS 卷实提，电话 40 个文件逐字节匹配，顶层 58 个语言目录。当前测试根中电话补入 12 个缺失文件共 509263 字节。另在干净暂存区按 323 个目录各选一份真实语言表提取，得到 16784 个语言目录。仅为表内容与原版相同的目标补齐目录，测试根与复用卷已安装应用共新增 17553 个目录，其中 851 个在已安装包内。没有改写现有文件或应用数据。备忘录、Safari、照片的顶层分别有 58、58、57 个语言目录，与原版暂存包一致。

Go 测试及构建、171 项启动与集成检查、24 项提取工具检查通过。只做了独立 ARM64 验证，尚未复验整机页面及目录数量对首次扫描的影响。

## 2026-12-30 09:58:56 UTC+08:00 · 提取系统输入法所需的英语与简体中文语言数据

第 235 轮 kbd[208] 访问 LinguisticData/Info.plist 失败，只有键盘布局无法提供词典、拼音音节表和语言模型。按同版 24C69 OS 卷补入英文、中文及简体中文必需资源树、en 子目录和两份原版元数据。没有修改输入法偏好或代替系统选词。

提取器 25 项单测通过，包含资源边界与目录穿越拒绝。独立提取并核验 152 个非空文件共 193369628 字节和 2 份元数据共 2058 字节，校验 plist，测试根仅补缺并核对内容。实际候选词和保存待同轮验证。

## 2026-12-30 10:20:48 UTC+08:00 · 记录第 236 轮冷启动、设置往返和拼音实测

只进行一次 24C69 原版复用卷冷启动，数据目录 build/phase5a-var-220，断网、时钟除数 6、进程上限 192，保留 RB_DISABLE_GPU=1 和应用 GPU。build/phase5a-all-236/phase5a.json 的首帧 327.141 秒，超过 180 秒目标。1178.130 秒关窗，退出 0，没有超时或残留宿主，另耗时 69.887 秒收集验证。自动 operable 和 settingsRoundTrip.roundTripVerified 均为 false，缺少索引、图标状态与帧关联证据。下面的窗口操作是手工路径证据，不覆盖自动判定。

build/merged236/host.jsonl 有宿主的采样中，进程均值 97.21、峰值 114，整机 CPU 均值 63.61%，按相邻采样相同 PID 与创建时间进程的 CPU 增量估计宿主合计约 39.27%，宿主私有工作集均值 6.96、峰值 8.38 GiB，提交均值 16.08、峰值 18.97 GiB，整机可用最低 7.47 GiB。包含交互，不作为空闲基线。PerfPowerServices 只拉起一次。

截图在 build/merged236。home-initial 仅电话有图标，其余四项灰块。home-after-settings、home-after-notes 和 home-final 都有五个图标，Dock 过渡仍有斑点，壁纸黑、备忘录与照片小组件白块。18 份临时目录和 47 份回传描述凭据签发数与消费数一致。关窗后数据库副本 poster 和 posterRoleMembership 均 0 行，插件数据下有 22 份时间线，chronod 的 36 个 HEIC 临时文件全部为空。凭据修复有效，尚未得到可用壁纸或组件内容。

约第 437 秒看到设置首页。Preferences[185] 进入通用、键盘、添加键盘，软键盘搜索 chi，选择简体拼音 QWERTY。先后返回主屏、进入备忘录、再次点设置，同一进程恢复原列表且保留拼音，底部上滑返回主屏。关窗后 .GlobalPreferences.plist 有 zh_Hans-Pinyin。列表图标缺失、部分导航按钮和搜索栏合成异常。MobileNotes[272] 冷启动后列表和正文均读回上轮 red，列表标题仍有 ON_MY_DEVICE_TY… 键名。点击地球键出现简体拼音，输入 ni 后退格并换行输入 nihao，无候选字，列表保存字母。退出后 NoteStore 副本 quick_check 为 ok，标题 red 和解压正文含 nihao 各一条。kbd[84/238/250] 同在 0x18c56daf0 空指针读取异常，第四个 kbd[290] 能查到中文音节和模型资源，未看到打开 sys.dic。中文选词未通过。未另起一轮。

## 2026-12-30 10:30:24 UTC+08:00 · 校验并转交原版容器服务给键盘的 Safari 容器凭据

第 236 轮 kbd[84/238/250] 都从 SafariCore 的 WBSSetUpAccessToAppDataContainerWithIdentifier 进入 sandbox_extension_consume，在相同指令 0x18c56daf0 读取空地址。核对原版缓存中的参数为 com.apple.mobilesafari。containermanagerd[34] 已查到对应的应用数据容器，随后 Sandbox 操作 5 返回 ENOSYS。按 Container.Class.appData.plist 和 container_sandbox_issue_custom_extension 支持携带接收方 PID 和审计版本的默认文件凭据。未定向请求仍拒绝。仅允许通过签名、身份和授权检查的原版容器服务向已通信且具有 otherIdLookup 与 storage.Safari 的 mobile 键盘签发。检查原版 MCM 标识、数据类别、目录卷和文件 ID、创建时间，接收时重验。会话内限量一次性转交，支持释放和退出清理，不额外授予文件权限，也不改写原版返回或输入结果。

原生回归通过，覆盖身份与授权、错误版本、错误接收方、重复消费、重复释放、无效元数据、同名目录重建和退出清理。独立用 24C69 信任缓存验证两份原版程序签名，DER 数据分别为 1008 和 7824 字节，复用卷精确匹配 1 个 Safari 数据目录。171 项离线回归、签名与三款暂存应用检查、宿主 x64 优化构建通过。仍有原来的 4 处 imeCaret 警告。尚未复验实际跨进程签发参数、键盘稳定性和拼音选词，本次无冷启动。

## 2026-12-30 10:36:06 UTC+08:00 · 支持壁纸描述目录的不可清理属性确认

第 236 轮 PosterBoard[140] 接收描述目录后可以写入角色、标识和 providerInfo.plist，但在建立 scratch 后开始删除整个描述目录，版本目录未写入。数据库副本 integrity_check 正常。原版缓存中 PBFPosterModelStoreCoordinator 的 ensureFileSystemIntegrity 调用 _accessQueue_correctPermissionsForInternalDirectories，后者对目录和标识文件调用 pbf_setPurgable:NO error:，失败时把错误传给创建者。该方法只读打开文件，调用 ffsctl 0xc0084a44，八字节策略为 0 时清除可回收属性，开启时为 0x18205。该命令在此进程返回 ENOTSUP 共 150 次。

宿主数据卷不会清理这些客体文件，支持文件属主或 root 对已存在普通目录及文件确认零策略，保持读写缓冲区、描述符、只读挂载和沙盒检查，不改变文件内容。非零策略、额外选项和路径式请求仍不支持。原生回归覆盖只读方式打开目录与标识文件、关闭后的描述符、无效指针、未登记属主、只读固件和非零策略。171 项离线检查及 x64 优化构建通过，保留既有 4 处 imeCaret 警告。未做冷启动，尚不能确认壁纸入库和显示。

## 2026-12-30 10:44:06 UTC+08:00 · 按原版 init 父进程条件接入移动账号的数据迁移服务

第 236 轮 assetsd 等待 com.apple.datamigrator，全部 19 次第 5 类换像拒绝均为该目标。核对 D27AP 24C69 清单中内核缓存摘要和原版隐式约束，第 5 类要求平台验证，父进程条件允许 init。仅实现本轮观测到的 init 启动 xpcproxy 后换像分支，保留其他父进程、直接启动及通用策略的现有限制。

要求匹配固件策略、系统服务上下文、bootstrap、mobile 身份与组，核对代理和目标的原版路径、标识、CodeDirectory 哈希、平台签名以及目标的信任表项与权限数据。原版两份文件离线通过，通用服务入口仍拒绝第 5 类。签名测试覆盖父进程、身份、端口、签名、类别等反例。三个预置应用校验、171 项离线检查与 x64 优化构建通过，保留既有 4 处 imeCaret 警告。未重启系统，尚未验证数据迁移、照片界面和相册访问。

## 2026-12-30 10:51:53 UTC+08:00 · 提取备忘录本机账户名称依赖的 AccountsUI 资源

第 236 轮备忘录列表截图显示 All ON_MY_DEVICE_TY…，NoteStore 与 WAL 的只读来源副本中，ZICCLOUDSYNCINGOBJECT.ZNAME 确有 ON_MY_DEVICE_TYPE。原版 AccountsUI 缓存包含该键，固件根此前只有 Info.plist 和签名，备忘录未找到 en.lproj。将 AccountsUI.framework 加入服务目录清单，并测试相邻同名前缀目录仍被拒绝。由同版 24C69 D27AP IPSW 提取目录，已核对 Info.plist 和 CodeResources 一致，只向测试根补入缺失资源，未修改账户或笔记。

独立 ARM64 程序调用原版 CFBundleCopyLocalizedString，补入前默认返回 ON_MY_DEVICE_TYPE，补入后默认和指定 en 返回 On My iPhone，指定 zh_CN 返回“我的iPhone”。26 项固件清单测试和 171 项离线检查通过。旧数据卷保存的名称是否由原版程序更新尚未验证。

另核对同轮组件证据，22 份 chrono-timeline 中 21 份位于 placeholders，只有 1 份位于 timelines。chronod 完整读出 18264 字节的备忘录正式时间线，其中包含文件夹及笔记链接。SpringBoard 两种组件的 snapshot-cache 打开均返回 ENOENT。图标 HEIC 为空与白块是否有因果关系仍未确认。本次未追加冷启动。

## 2026-12-30 11:14:33 UTC+08:00 · 记录第 237 轮五款系统应用和主屏实测

以 c3305ea 和 build/merged237 下固定构建运行一次 24C69 复用卷冷启动，沿用 220 数据、iDroid、时钟除数 6、离线、192 个进程上限及 1200 秒时限。build/phase5a-all-237/phase5a.json 记录首帧 212.281 秒，客体运行 1185.732 秒，窗口主动关闭，运行时退出 0，无超时或残留宿主，另用 87.116 秒收集证据。首帧面板来自 backboardd[30]，token 1，RGB 各通道仅 0 到 3。180 秒时仍有加载条，约 225 秒 home-initial.jpg 才有清晰的五个图标。自动 operable、settingsRoundTrip.roundTripVerified 均为 false，没有索引、图标位置和交互帧关联。本轮截图保存在 build/merged237 下，手工操作与自动结果分别记录。

host.jsonl 共 582 份有宿主的样本。首帧前 104 份宿主均值 82.88、峰值 114，整机 CPU 平均 87.16%，宿主私有工作集均值 5.10、峰值 6.99 GiB。首帧后 478 份含交互，均值 107.01、峰值 122，整机 CPU 平均 65.57%，私有工作集均值 8.50、峰值 10.75 GiB。全程宿主均值 102.70，整机 CPU 平均 69.43%，相邻采样相同 PID 和创建时间估计宿主 CPU 46.12%。私有工作集均值 7.89 GiB，提交均值 17.85、峰值 22.44 GiB，整机最低可用 5.14 GiB。约 1156 秒私有工作集峰值时，照片 1059、SpringBoard 1044、Safari 1022、电话 829、设置 818 MiB。无空闲结论。

照片[172] 能显示空图库，合集和图库选中态可往返。datamigrator[53] 完成第 5 类换像，assetsd[176] 收到其 19 次回复，Photos.sqlite 的 ZASSET 为 0，仍需本地样本。备忘录[199] 读回三条旧记录及 red 和 nihao，标题恢复 All on My iPhone，旧键名已不在 ZNAME。拼音键盘换行、输入 ni、退格生效，未出现候选，撤回本次输入。kbd[91/218/233] 仍因 0x18c56daf0 空读退出，容器服务向对应请求签发时三次 errno 3f，需核对真实路径长度。设置[250] 打开通用，上滑后再次激活同进程并恢复通用，图标缺失。电话[281] 标签已本地化，按 5、8 显示 58，删除位置图案缺失，单击直接清空，按 3 后再按删除也清空，未拨号。Safari[302] 有两组 WebContent、Networking 和 GPU，书签页和地址栏光标出现，IPHONE_USER_GUIDE_TITLE 仍显示键名，未验证联网。五个应用均通过底部上滑返回主屏。

PosterBoard[131] 收到 47 次描述凭据，清除可回收属性成功 175 次，五处 ProviderInfo.plist 返回 EPERM。保留 10 个描述目录，但每次创建 versions/0/scratch/SnapshotCache.cachedb 后均删除版本 0。关窗后从副本验证三库 quick_check 均为 ok，poster 和 posterRoleMembership 表为空。组件 21 份占位归档、1 份正式时间线，仍黑壁纸和两个白块。

## 2026-12-30 11:20:02 UTC+08:00 · 处理键盘容器凭据的原版 nofollow 路径标记

第 237 轮 containermanagerd 在确认 Safari 数据目录及 kbd 身份后，三次签发请求均因 ENAMETOOLONG 失败。原先离线用例只使用普通目录路径。核对原版 24C69 ContainerManagerCommon，canonicalURLForPart:partDomain:error: 后向 NSURL 调用 _URLByInsertingResolveFlags:1，随后委托 Swift URL.withUnsafeFileSystemRepresentation。独立 ARM64 程序 build/p2/urlflags237 验证该步骤会在文件系统路径前加 /.nofollow，普通 URL 不带此前缀。

只为键盘定向凭据增加相应的读取长度，剥离最多一次标记后必须完整匹配原有规范 UUID 数据目录，签发与消费均要求 O_NOFOLLOW_ANY，保留签名、权限、元数据、身份、目录 ID 及创建时间校验。凭据中只保存原有格式的规范路径。未增加全局 VFS 别名。

原生用例验证带标记和普通路径、重复或错误标记、额外路径分量、重放、目录替换及指向原目录的同名符号链接。链接用例实际执行且拒绝成功。171 项离线检查和 x64 优化构建通过，保留既有 4 处 imeCaret 警告。未追加冷启动，尚需确认整机凭据实际消费、kbd 稳定性和拼音候选。

## 2026-12-30 11:32:05 UTC+08:00 · 支持壁纸版本目录所需的 FinderInfo 包标志

第 237 轮 PosterBoard[131] 十次建立 versions/0/scratch 和 SnapshotCache.cachedb，随后两次读取 scratch 属性，未写入即回滚版本。核查 24C69 的 PBFPosterModelStoreCoordinator 和 PFServerPosterPath，创建版本时先用 NSURLIsPackageKey 标记 scratch，再设置 NSURLIsExcludedFromBackupKey。用临时独立宿主、隔离的数据目录和原版 Foundation 复现，框架从根卷查询 validattr 并缓存。只在数据卷声明能力仍然失败。在两个挂载点支持读取后，框架发出属性掩码 0x4000 的 setattrlist，传入 36 字节，其中 FinderInfo 第 8 字节为 0x20。

在 System Mode 通过 getattrlist 和批量读取返回 32 字节 FinderInfo，只读固件保留空字段。支持路径及描述符的单字段写入，沿用所有权、共享锁和变更通知。拒绝混合字段更新。全零清除并回收槽位。已有文件身份池追加键，只有保存该键时才需第 6 版，旧卷可继续读取。旧版宿主不识别第 6 版。未改固件、壁纸数据库或显示结果。

隔离 ARM64 程序以 501 身份新建目录，原版 Foundation 两次设置均成功，getattrlist 读回包标志，另一 URL 读回排除备份。另测 NSURLIsPackageKey 高层读取因未启动 com.apple.lsd.mapdb 返回 4099，留待整机检查。Windows 原生回归覆盖卷声明、布局、写入与清除、只读挂载、短缓冲区、无效指针与描述符、新旧持久格式和损坏记录。171 项离线检查、原生回归及 x64 优化构建通过，保留 4 处原有 imeCaret 警告。没有追加冷启动，未确认版本入库及壁纸画面。

## 2026-12-30 11:37:47 UTC+08:00 · 还原系统图标服务读取的三条 CoreGlyphs 固件链接

第 237 轮设置[250] 与 iconservicesagent[134] 之间的图标请求已收发，但图标服务反复读同一份 C48C08F6 开头的 .isdata。只读核查卷中 store-source-registry.map，电池、Wi-Fi、通用等 29 条源记录均指向它，84×84 图像的 28224 字节像素全部为零。另有两条 gear 记录指向全零的 180×180 图像。回溯第 223 轮生成首份透明缓存前，原版服务多次查询 CoreServices 下 CoreGlyphs 和 CoreGlyphsPrivate 时收到 ENOENT。

直接从 D27AP 24C69 的 OS 卷读取 CoreServices 目录项，确认 CoreGlyphs、CoreGlyphsPrivate、CoreGlyphsPriority 三个 bundle 均为指向 SFSymbols.framework 的相对链接。将这三条原始目标文本纳入已有的客体固定映射，readlink 保留原始双斜线，访问时按链接所在目录解析。仍不跟随宿主链接，不放行客体提供的父目录穿越。未修改固件或清理现有图标缓存。

Windows 原生用例验证链接、目录、子项身份、近似名称和既有别名。独立 ARM64 进程用 readlink、realpath 和成对 open/read 逐字节比对 110560296、18936008、217112 字节的三份 Assets.car，全部一致。171 项离线检查和 x64 优化构建通过，保留 4 处既有 imeCaret 警告。下次整机验证应排除旧全透明缓存命中，尚未验证原版渲染和图标显示。

## 2026-12-30 12:00:59 UTC+08:00 · 记录第 238 轮图标重建结果并补齐键盘 Lexicon 资源

使用 6a90360 的固定构建，复用 220 卷，iDroid、时钟除数 6、离线、192 个进程槽、1200 秒上限。关机状态下将 30 份旧图像及 2 份索引移到 build/p2/pre238，逐份比对哈希并保留原目录和 __cache_info__。另备份原始卷元数据。将上轮主屏、拨号盘两张测试截图复制到测试卷 Media/DCIM/100APPLE。没有改写客体数据库。一次冷启动，build/phase5a-all-238/phase5a.json 记录窗口首帧 221.031 秒，客体运行 1146.565 秒，主动关窗，退出 0，验证耗时 68.528 秒。没有残留宿主。首帧耗时以报告为准。180 秒仍为加载条。首次画面电话可见，另四个图标灰，之后逐个加载。最终主屏五图标可见，窗口截图前后均为 backboardd[30] 版本 50 序号 936。壁纸仍黑，两组件仍白。

build/merged238 下保存截图、frames.jsonl 和 host.jsonl。运行期取至第 1148 秒的 563 个含宿主采样点，含前台操作。进程均值 100.00、峰值 127，整机 CPU 平均 70.45%，相邻采样按 PID 和创建时间估计宿主 48.05%，宿主私有工作集平均 6.83、峰值 10.68 GiB，提交均值 16.79、峰值 23.01 GiB，整机最低可用 4.98 GiB。首帧前 108 份采样，平均 82.06 个进程、整机 CPU 87.22%、私有工作集 4.99 GiB。重建图标缓存，未测空闲。searchd 仍在 thread_set_exception_ports 后触发 ContentIndexExceptionHandler.c 断言。

设置[175] 版本 312 可进入通用、上滑返回、同进程挂起恢复。设置通用页恢复截图前后均为序号 288。settings-reactivated.jpg 和 settings-root.jpg 显示大部分图标已恢复。原版图标服务已打开 CoreGlyphs 图集。23 份有 graphic-icon 来源的缓存中 22 份像素非空，电池仍全零。自动 launched 为 true，firstFrameSynced、roundTripVerified 和 operable 仍为 false，未满足索引、图标状态及完整交互帧关联。备忘录[202] 首次启动时 SpringBoard 主线程向图标服务同步请求 972 字节，服务收到后在批量渲染中持续占满一个逻辑处理器，部分图标间隔 14 至 19 秒。RunningBoard 记录 process-launch 看门狗，进程被终止。主线程后来从 134 收到 336 字节回信，第二次点击未再拉起进程，黑屏后可上滑回主屏。未验笔记编辑。本轮未重复电话和 Safari。

照片[272] 可进图库和搜索，点击新版功能介绍的继续后回到搜索框，两张 DCIM 样本未入库。assetsd[247] 只查了 .MISC/Incoming。ni 能输入，候选栏为空。关窗后在副本核查，三个数据库 quick_check 均正常。ZASSET 为 0，poster 和 posterRoleMembership 各 1 条，34 个壁纸描述目录、35 个版本，MercuryPosterExtension[165] 已取配置并发送合成请求。壁纸显示仍未通过。chronod/icons 有 19 个零字节临时文件。

本轮 kbd[91/284] 成功消费 Safari 凭据，越过旧故障，改在 0x180600f94 空读。核对 24C69 的调用点 0x1cd85ba2c 和 0x1cd85ba3c，Lexicon 查找 vulgar_word_usage_database_schema.sql 失败后直接将空 URL 传给 CFURLCopyFileSystemPath。实卷此前只有 Info.plist 和签名目录。关窗后从同版 D27AP OS 卷提取 Lexicon.framework，核对 Info.plist 一致并补入缺少的 SQL 及四份数据文件。把此目录加入 phase5a.paths 及清单回归。未提交固件。独立 ARM64 程序使用原版 CFBundle 和相同资源名，修复前 URL 为空，修复后读回完整 1411 字节。SQLite 内存库执行原始 SQL 后 properties、vword_usage 建立成功，完整性正常。171 项离线检查通过。尚未复验键盘进程和候选，无追加冷启动。

## 2026-12-30 12:09:42 UTC+08:00 · 让系统 Metal 默认库使用当前主包并核对 Celosia 采样条件

第 238 轮关机后只做离线检查。设置电池图标所涉 CoreGlyphs 路径通过原版 CFBundle 与 NSString 解析均可取到图集，暂不放宽路径权限。壁纸配置的标识为 celosia.timeOfDay。MercuryPosterExtension 的 0xe188c（相对镜像基址）调用 newDefaultLibrary。此前继承的实现虽能读原始库并返回正确函数类型，产生的库没有宿主句柄，独立 ARM64 检查在类型校验返回 7。系统 Metal 插件现将无参数入口交给现有主包资源、库切片和设备加载路径。未修改固件或替换壁纸。补入主包缺少默认库时返回空的回归。

两次 arm64e 插件构建和 24C69 dyld 加载测试通过。使用部署产物和原版 Mercury 默认库，build/p2/mercury238/final.log 中 celosia::vertexShader 与 celosia::fragmentShader 句柄及类型正常，两个布尔常量的四种组合均专门化成功。另用 add_one 样例验证可建立计算管线。探针客体均退出 0，因用 --frame 连接图形设备且没有提交帧，外层返回 125，不能用于画面验收。同库 shippou::two::compute 另遇 DynamicCall 不支持，与当前壁纸区分。

Celosia 在 0xe18b8 检查 2 或 4 倍采样，不支持时走 0xe196c 记录 MTLDevice does not support sampleCount 后退出初始化，没有单采样回退。目前插件只支持单采样。原版管线还要求颜色格式 81 和深度格式 250。没有虚报采样能力，没有追加冷启动，仍需真实多采样、格式支持及屏幕验证。

## 2026-12-30 12:15:43 UTC+08:00 · 为 Vulkan 图形桥加入多重采样解析和 Celosia 所需附件格式

原版 Celosia 在主包库加载后必须通过多重采样检查。先让图形桥真实执行，保留旧的 44 和 48 字节管线头，在格式之后可追加 2 或 4 的采样数字段。深度附件用可选第三个尺寸字段传递同一采样数。支持 BGRA8Unorm_sRGB、Depth16Unorm。驻留目标的多重采样提交先创建受大小限制的私有颜色附件，按绑定拆分时保留中间采样，最后一组才解析到目标。拒绝加载不存在的旧采样、附件采样不匹配、混合采样数及不支持的拷贝。客体尚未开放多重采样能力。

使用工作区固定 Rust 1.98.1 离线重建 wsm_reims.dll。原版 24C69 Mercury 库的顶点和片元函数在颜色 81、深度 250、采样 2 和 4 下各四组布尔常量均建立真实 Vulkan 管线，翻译器报告精度提示。新增 8×8 像素回读测试，半覆盖和全覆盖红色分别为 138 和 188，同深度第二次绘制绿色为零，覆盖无效长度、采样及加载错误。首次完整 GPU 回归缺少 build/gpu，按原构建流程编译 ARM64 测试程序后重跑，13 项全部通过。未冷启动，尚未验证壁纸纹理和画面。

## 2026-12-30 12:21:06 UTC+08:00 · 接通 Metal 临时多采样附件与原版 Celosia 管线

按 MercuryPosterExtension 的 0xe3258 至 0xe331c 复查，原版使用 textureType=4、storageMode=3、usage=4，先申请 Depth16 再用同一描述符申请 BGRA8 sRGB。Metal 设备按采样数实际探测 1×1 深度附件，释放后仅在当前设备缓存成功结果。支持 2 和 4 倍临时附件，校验采样、尺寸、格式、解析目标及加载和存储动作。跳过客体像素副本，结束后释放临时深度句柄。单采样管线保持旧参数布局。补齐图形桥 BGRA8 sRGB 采样上传。未支持跨提交加载多重采样、持久多采样存储、多重采样模板或直接绑定 sRGB IOSurface，超出单次提交容量时返回失败。

重建两个插件、metalpass 和 Rust 图形桥，已将校验一致的 DLL 放入 iNT/build。24C69 arm64e 插件加载回归及完整 GPU 13 项测试通过。新增独立 ARM64 用例，负例拒绝缺少解析目标的编码器，正例从 2 和 4 倍临时附件各读回 64 个像素并校验颜色与边缘。最终系统插件在 build/p2/mercury238/armms.log 中提交成功，celpipe.log 中原版 Celosia 的 4 种常量与 2 种采样组合共 8 条管线均创建成功。两探针客体退出 0，外层 --frame 无窗口帧返回 125。未重启系统，未绘制真实壁纸场景或验证主屏。

## 2026-12-30 12:27:29 UTC+08:00 · 为系统共享 IOSurface 增加 BGRA8 sRGB 视图

核对 24C69 MercuryPosterExtension 的 0xe5d58 和 0x14998，前者给多采样目标设置解析纹理，后者通过 IOSurface 创建 Metal 纹理。旧插件只能绑定 BGRA8Unorm，无法作为 Celosia 格式 81 的解析目标。保留同一 D3D11 BGRA8 共享图像及原始传输格式，仅为请求方创建带 sRGB 转换的 Vulkan 视图。请求字段 b 只接受 0 和 81，保留原有本地 ID、所有权、大小及锁检查。旧桥仍能绑定线性视图，缺新导出时拒绝 sRGB 请求。ARM64 构建流程也检查新导出。

本机 x64 系统宿主、两个插件和 Rust release DLL 已重建，4 条既有 imeCaret 警告。trust_ports、system_gpu、system_gpu_panel 及 13 项 GPU 回归通过。交替以线性和 sRGB 视图首次绑定同一共享图像，跨客户端检查各分量和 alpha。经 IOSurfaceStore 的第二个任务写入后，第一个任务锁定可读回正确字节，非法格式及越界参数仍被拒绝。独立 ARM64 通过原版 MTKTextureLoader 读取 7 张手机花瓣 PNG，启用私有存储和 mipmap 并关闭 sRGB 解码，7 次拷贝均完成。见 build/p2/mtk239/mtk.log，客体退出 0，外层 --frame 没有窗口帧返回 125。未验证 Windows ARM64 构建和整机壁纸，本次未冷启动。

## 2026-12-30 12:37:59 UTC+08:00 · 补齐主屏小组件的原版场景和快照渲染器

离线解读第 238 轮原生 Persist/0000000000000016.tracev3。SpringBoard[26] 的映像版本 27 有 255 条 com.apple.chrono.WidgetRenderer-Default 启动失败，RunningBoard 返回无法取得有效 LSApplicationProxy。测试根和三个现有 csstore 均缺少该应用。原版 24C69 D27AP OS 卷的 Default、Snapshots 均为隐藏的 iPhone 系统应用。补录两个应用、启动故事板、签名及三个框架资源目录。未加入 CarPlay、StandBy 等其他设备或场景应用。

按两个原版 CodeDirectory 的标识及哈希、系统静态信任缓存类别 14 和签名 DER 中的 com.apple.chrono.widgetRenderer 布尔值匹配，沿用 init 父进程、平台、签名及容器一致性检查。未添加常驻进程，未修改 LaunchServices 数据库、图标缓存或布局。离线从同版 IPSW 提取，逐字节比较后仅在 build/home220/root 新增缺失的 19 个文件共 200703 字节。171 项 Python 测试、签名正反例、三款暂存应用及新增 --widget-renderers 实卷核验通过。x64 优化构建通过，保留既有 4 条 imeCaret 警告。尚需下次实际启动确认旧库刷新、应用换像与小组件内容。

## 2026-12-30 12:49:52 UTC+08:00 · 支持 Foundation 替换现有文件所需的批量权限和元数据操作

第 238 轮 lsd[48] 写出了临时 csstore，但在替换前 access_extended[284] 返回 ENOSYS，旧主库保持原时间。在隔离的 build/p2/replace239 中使用同版原生 NSFileManager 的 replaceItemAtURL 复现，逐次定位到 _WRITE_OK、listxattr 和创建时间加权限位的混合 setattrlist。参考 Apple XNU bsd/vfs/vfs_syscalls.c 的 access_extended 和本地 sys/unistd.h，校验表界限、重复路径及独立的逐项错误，只支持基础读写执行权限。未覆盖的授权类型仍拒绝。枚举只返回客体可见的扩展属性，保留容器管理器和身份检查。

系统模式将客体创建时间作为独立属性，保留 Windows 文件 ID 和创建时间作为所有权索引。在文件锁内同时更新模式、时间和可选 FinderInfo，拒绝越权、长度不足和异常纳秒值。仅在需要存储新字段时升级到 v7，旧卷 v2 至 v6 仍可读，旧宿主不能读取含 v7 字段的新卷。独立模式只允许可写数据目录内普通文件且权限保持原值，按 100 纳秒粒度写回时间。

x64 优化构建通过。独立测试以原版 Foundation 成功替换目标，新增中文路径下连续五次应用启动的持久化回归，核对更新内容、临时文件消失和读回。39 项 ARM64 运行时、原生内存与等待、171 项离线测试通过。系统模式的主库发布及小组件重新注册仍待实测。

## 2026-12-30 13:11:37 UTC+08:00 · 记录第 239 轮主屏小组件、应用交互及内存上限故障

一次冷启动复用 220 数据卷及 24C69 D27AP 测试根。af8c631 固定构建，iDroid、离线、时钟除数 6、RB_DISABLE_GPU=1、192 槽位、1200 秒上限。保留图标缓存。关机时将缺少 WidgetRenderer 登记的三份 csstore 移至 build/p2/pre239 并比对哈希，另备份卷元数据。将测试截图副本放入 DCIM/.MISC/Incoming，未改写应用数据库。包含索引重建，不能据此判定日常冷启动性能。两个新库的 rename 均成功，主库 7030212 字节，SystemDataOnly 6785076 字节，均含两个渲染器标识。这是重建路径，不能证明系统已成功覆盖存量数据库。

build/phase5a-all-239/phase5a.json 首帧 511.453 秒，backboardd[30] 版本 52 token 1，首个主屏截图 token 17。1184.828 秒正常关窗，验证 18.922 秒，退出 0，未超时，未见残留宿主。build/merged239 保存 host.jsonl、frames.jsonl 和截图。580 个运行期采样点含前台交互，宿主进程均值 96.56、峰值 125，整机 CPU 均值 72.19%，同 PID 和创建时间的相邻 CPU 增量估计宿主 48.81%。私有工作集均值 6.79、峰值 11.44 GiB，提交均值 15.58、峰值 22.28 GiB，最低可用 4.38 GiB。未出现 table full 和 watchdog-request。33 份 Worker 日志报告客体私有内存超限，其中 aonsensed 14、liveactivitiesd 5、nehelper 5、lsd 1。lsd[49] 发布后退出，149 接替。SpringBoard[26] 曾等待 com.apple.sessionservices。liveactivitiesd[187] 的启动上限为 10 MiB，接收的 LS 内存条目为 7045120 字节，不能据此认为整段均计入私有内存。

home-first 仍见图标占位，home-after-photos 和 phone-home 中五个图标均已出现。WidgetRenderer_Default[204] 真实启动，主屏备忘录显示的标题、摘要和时间与 notes-list 相符。Persist/0000000000000017.tracev3 中 SpringBoard 版本 27 无该渲染器启动失败，版本 372 的照片时间线文件缺失报错 10 次，显示占位。Mercury[208] 完成 7 次纹理拷贝提交，格式 81、深度 250、2 倍采样管线成功，未见壁纸绘制提交。版本 379 有 764 次 RBSServiceErrorDomain 扩展点断言失败，尚未证实因果关系。

备忘录[233] 和照片[266] 分别在新建笔记和搜索时因 NSInvalidArgumentException 向数组插入空的 objects[0] 退出。kbd[94] 成功打开 Lexicon 的 SQL 和简体中文语言模型，未能验证中文选词及保存。assetsd[214] 两次读 Incoming，Photos.sqlite 中 ZASSET 仍为零。三份 SQLite 副本 quick_check 通过。电话[295] 显示 5、58，右侧退格位置点一次清空两位，图案仍缺，未拨号。设置[318] 显示首页，关窗前仅部分图标回填。未重复 Safari。主库超过自动检测器的 4 MiB 读取上限，报告 lsdIndexed、iconStateLocated、settingsRoundTrip.roundTripVerified、operable 均为 false。保留原报告和画面证据，未判定全部通过。

## 2026-12-30 13:15:58 UTC+08:00 · 补齐备忘录与照片首次显示键盘时所需的滑行输入教程

第 239 轮原始诊断中 MobileNotes[233] 和 Photos[266] 的首次异常栈前 16 帧相同。UIKitCore 的 UIContinuousPathIntroductionView 在 0x18503101c 取教程 URL，0x1850310d4 创建播放器项目，0x18503117c 将空项目放入数组触发异常。原 Artwork.bundle 仅有 Info.plist 和 Assets.car。固件清单加入浅色和深色的 UIKeyboardContinuousPathIntroduction 视频并增加回归断言，保留系统教程和用户设置。

从同版 24C69 D27AP 固件补入本地测试根，逐字节核对 282378 和 450560 字节的资源，仓库不包含固件。独立 ARM64 探针使用原版 NSBundle 与 AVFCore，补前缺少 URL 和播放器项目，返回 22，补后两种外观均能创建项目、数组和队列，返回 0。证据在 build/p2/intro240。171 项离线测试通过。未追加冷启动，整机中文输入与保存仍待验证。

## 2026-12-30 13:20:03 UTC+08:00 · 按可回收状态核算私有页并在再次写入时恢复计费

第 239 轮有 33 个 Worker 触及客体私有内存上限。对照本地 XNU vm_map_reusable_pages 和 vm_map_reuse_pages，发现此前写过的匿名页仅在解除映射时退账。对有内存限制且按需分页的进程，MADV_FREE_REUSABLE 在完整范围校验后仅退回已计费、可写、可释放的私有匿名页，保留内容。排除共享、文件、永久映射和 purgeable 等页。显式 REUSE 或下一次写入恢复计费，普通 FREE 不退账。保留原上限和超限行为，未向 Windows 释放物理页。

在 Unicorn 补丁中只清除对应页的可写转换，覆盖 TBI0 别名、主表和 victim 表。实测同一槽位的无关映射未重新填充，128 遍读 1024 页仅填充 1024 次。原生内存测试覆盖重复提示、跨空洞、数据保留、重写、显式复用和再次超限。x64 优化版和 Unicorn 重建成功，39 项 ARM64 运行时、171 项离线测试通过。未追加整机启动，不据此推断服务退出数或整机内存下降。

## 2026-12-30 13:21:51 UTC+08:00 · 识别较大的 LaunchServices 库和复用数据卷时的主屏布局读取

第 239 轮两份发布的 CSStore 分别为 7030212 和 6785076 字节，均超过原 4 MiB 探测上限。只将该类文件上限提至 8 MiB，保留内部长度及镜像、路径、链接、成功发布与应用标识配对校验。单独记录已验证的 SpringBoard 连续打开、查询、完整读取和关闭 IconState.plist 的证据。读取和保存分开报告，保存优先，最终文件仍需匹配大小且通过二进制 plist 校验。

172 项离线测试通过。只读重放第 239 轮，两个库均识别 Preferences，60653 至 60656 行读取 1092 字节，最终设置位置为第 1 页第 5 项。lsdIndexed 和 iconStateLocated 为真，roundTripVerified 仍为假。未修改原报告、数据卷或应用往返验收条件。

## 2026-12-30 13:26:06 UTC+08:00 · 支持 SpringBoard 向指定壁纸扩展交付快照临时目录

第 239 轮版本 27 的 SpringBoard 五次向 PID 208 签发 PFTemporaryDirectory/SandboxExtendedURLRW 目录失败，错误 78。版本 379 的 Mercury 收到相同的五条 URL，均因无令牌导致 PFSandboxExtendedURL、PUIPosterSnapshotDestinationFinalizer 和 BSAction 解码失败。核对原版 PosterFoundation 0x1c747bd88、libsandbox 0x2d13d6f10，实际调用为读写类、规范路径、标志 0x30002、指定 PID 与审计版本。对照本地固件的 EXExtensionPointIdentifier，匹配已固定签名的八个提供者。

沿用 PosterTransfers 一次性传递，校验 SpringBoard 镜像及签名、目标进程身份、目录属主、文件标识与创建时间。仅接受规范前缀及六位字母数字后缀，禁止链接和派生描述符，任一端退出时清理。原生回归覆盖签发方身份、错误扩展、路径越界、代次、回收、令牌重放、创建时间不一致和 Mercury 进程按原 ABI 领取。x64 优化构建、39 项 ARM64 运行时和 172 项离线测试通过。未冷启动，实际跨进程签发和壁纸显示待确认。另有 764 次延长渲染断言失败，未改变 RunningBoard 的验证结果。

## 2026-12-30 13:30:28 UTC+08:00 · 支持照片写入任务和备忘录需要的同步打开与文件锁

第 239 轮 assetsd[214] 的原版统一日志确认传入两个 Incoming 文件并提交恢复任务。随后 103 次尝试以 0xaa1 创建 PhotoData/imagewriter 都返回 EINVAL，另有 0x24 活动探测、0xa91 事务和备忘录的 0x220 数据库锁打开失败。对照本地 XNU 的 fcntl.h 与 _o_sync.h，将 O_SYNC 写操作映射到 NT FILE_WRITE_THROUGH，打开时共享锁和独占锁沿用现有 flock 表。校验访问权限后先释放卷元数据锁，再等文件锁，获得锁后才允许截断和发布描述符。非阻塞冲突返回 EAGAIN，最后一个副本关闭时释放锁。

新增原生文件回归和 ARM64 dataops 实际系统调用，验证同步标志、排他创建、别名、普通读、重复描述符、共享锁与非阻塞冲突保留内容。x64 优化构建、独立跨进程文件锁、原生内存测试、39 项 ARM64 运行时和 172 项离线测试通过。未改写相册数据库。图片后续是否被原版恢复任务接收仍需整机验证。

## 2026-12-30 13:51:29 UTC+08:00 · 记录第 240 轮冷启动、主屏恢复和三款应用交互

- 使用 b0ff454 的 x64 宿主，iDroid 默认策略，离线、复用 var-220、390×844@3、时钟除数 6、进程上限 192。只启动一次，首帧上屏 205.344 秒，13:34:12 序列 18 已有五个真实图标。1178.806 秒关窗正常退出，未触发 1200 秒超时。自动报告只确认目标映像及面板，以下互动由窗口截图与日志单独核实。
- 577 个含 iuwp.exe 的约两秒采样，进程均值/峰值 95.14/121，整机 CPU 73.37%/100%，相邻样本同 PID 及创建时间的宿主 CPU 估算 47.45%/91.13%（漏计短命进程），宿主私有工作集 6.17/8.71 GiB，私有提交 15.32/20.12 GiB，就绪类宿主线程 27.94/101，整机最低可用 7.09 GiB。前 199 秒整机 CPU 平均 89.34%。不作为纯空闲指标。
- 照片进入图库和搜索，assetsd 能打开 imagewriter 并检查两份 Incoming 图片，但 ZASSET 仍为 0。搜索聚焦后 Photos[177] 向媒体服务发送含内存对象的消息返回 0x1000000c，libxpc 随后中断。备忘录小组件从已有笔记更新为 New Note，能新建笔记，显示拼音键盘和候选，未验证汉字写入保存。
- 再次切换备忘录时 backboardd[30] 接收来自 222 的 0x9c43 消息遇到 shared memory entry quota exceeded，随后重启显示服务。约 930 秒时主屏先有两个图标，结束时五个齐全，两组件白块。SpringBoard[275] 两次发出快照目录授权，Mercury[332] 两次消费成功，仍无可见壁纸。电话显示 5、58，右侧无退格图案，点击后仍是 58，未拨号。
- 本地证据 build/phase5a-all-240/phase5a.json、workers、build/merged240/host.jsonl、frames.jsonl 和 home-first、home-note-updated、photos-library、notes-pinyin、home-retry、phone-final、home-last 等 JPG。未再冷启动，四类验收仍有缺口。

## 2026-12-30 13:52:30 UTC+08:00 · 补齐电话拨号盘使用的 CallsDialer 图集

- 第 240 轮 MobilePhone 查找 keypad-delete-arrow 和 keypad-delete-x 均未显示。D27AP 24C69 同版 OS 的 CallsDialer.framework/Assets.car 同时包含两项，原测试根只有框架元数据。将这一个资源加入提取清单与断言，仅向本地测试根新增缺失的原版文件，未提交固件。
- 独立 ARM64 探针通过 NSBundle 和 UIImage 分别加载两个名称。补齐前首项为空退出 12，补齐后原版 UIKit 打开 642456 字节图集并成功返回两张图，退出 0。169 项离线回归、1 项模块检查和 2 项入口测试通过。尚未用完整电话界面验证按钮可见或退格动作，未追加冷启动。

## 2026-12-30 13:58:02 UTC+08:00 · 按显示合成负载限制内存条目并保留配额不足时的接收语义

- 第 240 轮 backboardd[30] 在备忘录 0x9c43 多描述符消息中途抛出 shared memory entry quota exceeded。日志里 412 个普通导入、4 个 surface、33 个本地创建请求的累计尺寸约 60 MiB，包括已释放的项，提示小图层数量上限先于字节上限触发。
- 只有实际持有 scanout 回调的显示服务按 64 MiB 预算与 16 KiB 页数限制条目，仍受 Mach 名字空间限制。普通进程维持 256 项，所有进程保留 64 MiB 上限。导入时条目或名称不足会置空该描述符、记录数量和字节并在接收时返回已有的 Mach 消息体空间错误，保留其余描述符。
- 在真实桥上用两个测试服务、255 个已有条目和一对新描述符验证普通进程短缓冲重试、部分交付、显示接收 257 项和释放后再次接收。trust_ports 默认、--service-bootstrap、--boot-statuses、--hybrid-notify 均通过。未再冷启动，尚需实机验证连续切换应用时的稳定性。

## 2026-12-30 14:02:48 UTC+08:00 · 让 libxpc 匿名共享页同时支持 Mach 传递和派生进程继承

- 第 240 轮照片搜索触发键盘教程，Photos[177] 为媒体服务建立 16 KiB、权限 0x400043 的内存条目后，发送返回 MACH_SEND_INVALID_MEMORY，libxpc 随即中断。匿名 VM 页原先只保留可继承的本地 section，缺少会话地址，无法作为实时读写别名发送。
- 在桥上增加可选的完整 section 句柄复制接口。可传输的新匿名掩码读写页使用同一份 WSM 映射，spawn 继承句柄及消息都指向这些页。仍拒绝截取子范围、文件租约和非完整映射，旧桥及超出消息容量时保留原本继承路径。未复制快照来模拟双向写入。
- 离线构建 x64 WSM 桥、会话组件及宿主，IPC 库 54 项、桥 46 项通过。合成 ARM64 夹具分别覆盖 0x5e000001 单页和 MAP_SHARED 64 KiB，释放再导出、双向首尾写入、注册端口继承和换像等 7 项通过。Windows 原生内存、重新构建的 trust_ports --service-bootstrap、39 项运行时与 172 项离线检查通过。未追加固件冷启动，尚未验证真实照片搜索和播放链路。
- 进一步解析本轮 Persist/0000000000000018.tracev3。assetsd 明确以 malformed incoming filename 忽略 IMG_0003.JPG 和 IMG_0004.JPG，恢复目录不能直接用普通 DCIM 文件名。PhotosReliveWidget 三次返回 CHSErrorDomain 1103 缺少 Intent。Mercury[170] 有 490 次 FinishRender 断言失败，RunningBoard 未识别 com.apple.posterkit.provider，原版 Info.plist 确实声明了此扩展点。以上是独立待查路径，尚未确认是否足以解释全部症状。

## 2026-12-30 14:06:25 UTC+08:00 · 补齐照片小组件默认配置依赖的 AppIntentSchemas 数据库

- 240 轮 chronod 在请求 PhotosReliveWidgetFeaturedConfiguration 和 PLPhotosReliveWidgetConfigurationIntent 时连接 com.apple.linkd.registry 失败，随后使用 noIntent 请求照片时间线，扩展返回 CHSErrorDomain 1103。13 次 linkd 退出均报告 AppIntentSchemas/Database.swift:69 databaseFileMissing。
- 从 24C69 D27AP 原版 OS 提取 AppIntentSchemas.framework/AppIntentSchemas.sqlite（8953856 字节），加入固件清单及清单测试，仅向 build/home220/root 补入缺失的同名资源。未改动组件偏好、缓存或时间线，未提交固件。只读 quick_check 正常，797 个 schemaRecord 中有 62 条属于 photos。
- 独立 ARM64 探针调用原版 SchemaLibrary 构造函数，缺库时复现相同的 Swift 异常地址与调用栈。补齐后初始化成功，放宽探针指令和时间限制后读取 domains 返回成功，退出 0。169 项离线回归、1 项模块和 2 项入口检查通过。尚未重新冷启动，仍须验证 chronod 成功取得默认配置、组件有内容。

## 2026-12-30 14:10:22 UTC+08:00 · 让 RunningBoard 识别已有的受限进程路径查询能力

- 第 240 轮 runningboardd[21] 注册会话代理成功，但 Sandbox 自查 process-info-pidinfo 时收到 ENOSYS。原版 RBSExecutablePathForPID 在首次查询时缓存该结果，统一日志中 238 次拒绝查询路径，包括刚解析为 MercuryPoster 的 PID 170。这会阻止 RBXPCBundleProperties 通过可执行文件读取扩展的 Info.plist。
- 仅在当前根服务通过现有签名和身份检查、会话实际接受代理注册且连接有效时，向其无过滤器的自身查询返回允许。普通服务仍被拒绝。未改动 proc_pidpath、端口或映像授权，查询其他进程时仍须满足既有审计版本与已观察对端检查。
- 重编 x64 宿主、native_memory 和 trust_ports。原生测试覆盖 PosterBoard 自查拒绝、跨 PID 拒绝，桥测试覆盖注册前、注册成功和非代理根服务、GID 变化。四组 trust_ports、7 项合成进程和 39 项运行时测试通过。未冷启动，尚未验证 Mercury 断言和实际壁纸画面。

## 2026-12-30 14:12:06 UTC+08:00 · 使用系统照片写入器生成图库恢复样本名称

- 对第 240 轮 assetsd 的 malformed incoming filename 逐步核对。原版 DCIMImageWriter 生成的名字包含百分之一秒的绝对时间、双下划线、资源 UUID 与扩展名。PLImageWriter 通过双下划线分段后才提取 UUID。
- build/p2/photo241 的独立 ARM64 探针在原系统库中验证旧名 IMG_0003.JPG 被拒绝，生成两份相机写入名并通过 PLImageWriter 读回各自 UUID，退出 0。原始样本均为 392×876 JPEG，已核实与 100APPLE 中两张测试截图逐字节一致。仅在关机的复用测试卷 DCIM/.MISC/Incoming 以新名称排他创建副本，保持旧文件不变。未写入 Photos.sqlite。尚需观察实际导入、缩放和切换。

## 2026-12-30 14:33:51 UTC+08:00 · 记录第 241 轮复用数据卷冷启动及四个应用的交互结果

- 仅一次系统启动。build/phase5a-all-241/phase5a.json 和 build/merged241 下截图、帧号及 host.jsonl 留存本地。iDroid 默认策略，reuse-data，离线，时钟除数 6，窗口 390×844@3，RB_DISABLE_GPU=1。首绘 208.953 秒，约 210 秒已见主屏和占位。运行 1173.785 秒后关窗，退出 0，未超时。自动检查只认定目标映像和面板，未认定整机可用。
- 有宿主的 574 个采样点平均 102.11 个、峰值 125，整机 CPU 平均 77.46%，相邻两次都在的宿主进程 CPU 估算 52.36%。宿主私有工作集总和平均 8.11、最高 12.06 GiB，私有提交平均 17.82、最高 22.99 GiB，系统最低可用 3.94 GiB。启动和操作混合样本，不代表稳定空闲。无进程表满、backboardd 条目不足或异常退出，最终帧序号 1299。仍有服务反复退出，其中 linkd 6 次超过私有内存限制。
- 五个图标最终均可见。备忘录用拼音输入、退格、选字并添加感叹号，列表第 6 条为“你好！”，停机后在副本上解压 NoteStore 正文确认。后台进程被 SIGKILL 后再点图标黑屏。组件停留旧标题。照片搜索可唤起键盘和候选栏，assetsd 已将两份样本移到 100APPLE，但 O_SYMLINK 打开普通文件收到 EINVAL，Photos.sqlite 中 ZASSET 为 0，组件仍占位。
- 电话读取 CallsDialer 图集成功，首次提交 66 个描述符时 0x9c43 返回 0x1000000e，统一日志证实 msg too large，两次前台均为黑屏，未拨号。设置原彩显示已由开切为关并在重进面板时读回，保留该测试卷状态待跨启动复核。未测 Safari。壁纸仍黑，Mercury 已拿到快照，随后两次报告缺少 newTextureLayoutWithDescriptor:isHeapOrBufferBacked:。没有将上述项目判为整体验收通过。

## 2026-12-30 14:36:15 UTC+08:00 · 允许合成事务在原有字节预算内发送更多小型共享段

- 第 241 轮 MobilePhone 的首条 0x9c43 包含 66 个描述符，提交前创建 65 个内存条目，客体日志明确记录 Failed to commit transaction 和 msg too large。图集已打开，但整条图层事务被拒绝。
- 使用现有 WSM 会话测试构造多条目事务，原来的 64 段限制下 66 段复现失败。发送、排队与接收共用上限改为 128 段，保留 16 MiB 消息和待发字节限制、接收条目数与字节配额、文件端口权限和释放语义。没有调整宿主进程数量上限。
- 测试中 129 段仍被拒绝，66 和 128 段逐条检查接收内容、释放并复用原端口。trust_ports 的四组测试全部通过。真实拨号盘需在后续合并验证中核对。

## 2026-12-30 14:37:21 UTC+08:00 · 支持照片入库前用 O_SYMLINK 只读打开普通文件

- 第 241 轮 PLImageWriter 已恢复两张 JPEG 并复制到 100APPLE。addAssetWithURLs 随后报告无法打开，两个 open 的标志都为 0x200000，日志中的 errno 16 为十六进制 EINVAL，之前在通用标志检查处被拒绝。
- 普通文件允许 O_SYMLINK 只读探测，继续使用同一套挂载、重解析点与权限检查。末级为客体投影链接时拒绝用目标代替链接描述符，不扩展写入、创建或截断权限。未实现链接自身的描述符。
- inbox 原生回归通过，覆盖 /var 前缀下普通文件字节读回、直接别名拒绝、截断组合拒绝，主机可创建符号链接时还检查链接拒绝。未改写图库数据库，实际导入、缩放和切换待合并验证。

## 2026-12-30 14:39:34 UTC+08:00 · 补齐 Mercury 快照渲染请求的 Metal 纹理布局查询

- 241 轮 MercuryPoster 两次成功取得 poster-snapshot 后，GPU 插件均报告 newTextureLayoutWithDescriptor:isHeapOrBufferBacked: 未识别。根据 24C69 原生类的方法和本地插件真实内存布局，复用 makeLayout 校验描述符及所有层级和切片，返回尺寸、对齐和复制粒度。查询不分配像素，不保留可变描述符。堆查询走现有缓冲区分配规则。
- 重建两个插件和 metalpass。原生 arm64e 系统插件加载探针校验 2048 字节布局和 16 字节对齐，普通插件测试覆盖 21 字节多级纹理对应 32 字节堆分配、随后修改描述符和释放回收，GPU 13 项回归均通过。
- 这一步覆盖布局查询。尚未验证 Mercury 后续调用或最终主屏壁纸，未新增系统冷启动。

## 2026-12-30 15:45:58 UTC+08:00 · 按 iDroid 修复启动身份、退出通知和 Jetsam 三项 P0

沿用第 241 轮的问题样本，对照相邻 iDroid 仓库的 98d6e2f2。保留 Windows 一客体一宿主和现有私有桥的授权边界，未增加常驻服务。

- **P0-1**　让已经创建但还未发出首条 IPC 的进程可被 RunningBoard 识别。launchd 在恢复直接启动的 mobile 工作进程前暂存已核验的签名和 BSD 信息。工作进程正式发布后替换暂存信息。xpcproxy 换入应用或扩展时，在 NOTE_EXEC 前按新审计代次发布。只允许已核验的 runningboardd 查询同一父任务下符合角色条件且仍存活的目标，按任务编号、代次和令牌校验旧名称、签名和进程信息。保持收件记录、前台授权、进程控制和任务名转发的原有条件。
- **P0-2**　接收权交给另一进程后，原持有者已经取得的一次性发送权仍须指向同一个端口对象。沿用已有的端口回归样例和桥接操作 16，补齐入队前逐个建立共享权利、成功后保留客体名称、失败时静默撤销和重试时重新枚举。覆盖普通发送权为零、多个别名、队列已满、516 字节回复、584 字节退出消息和未使用权利恰好一次通知 71。尚未交付的排队描述符和同一消息同时转交两种权利不在本轮覆盖内。
- **P0-3**　受信的系统启动同时启用服务策略和 idle-exit 时，直属受管工作进程保留私页记账和超限提示，避免 linkd 等服务从 dirty 转为 clean 后因下一次写页直接退出。PID 1 根据宿主内存压力回收符合条件的空闲服务，严重物理内存压力在首分钟内也能触发。保留前台和核心服务保护，其他模式仍执行原有限额。以客体 PID 标记会话记录，跨换像保留显式限额和优先级更新。按 iDroid 返回优先级、状态和 user_data，另支持命令 8 读回命令 7 的双限额及属性。
- **验证**　x64 优化宿主和配套私有桥构建通过，IPC 核心 55 项及桥接 47 项通过。trust_ports 默认、--service-bootstrap、--boot-statuses 和 --hybrid-notify 均通过。codesign 签名样本、native-memory --jetsam 及完整 native-memory 均通过。覆盖首条消息前查询、过期代次与退出、权限隔离、私页重新写入、断言解除和槽位复用。构建仍有原有的 imeCaret 初始化及 Winsock 头文件顺序警告。
- **范围**　验证产物位于 `build/p2/p0identity`，未覆盖常规启动目录。正式构建需使用 `.\build.ps1 -Bridge` 同步更新 iuwp.exe 和 iuwp_phase3.dll。按要求未运行系统冷启动，尚无整机资源变化、应用重启或最终界面验证结果。

## 2026-12-30 16:05:25 UTC+08:00 · 完成第 241 轮静态审查提出的四项 P1 改动

沿用相邻 iDroid 98d6e2f2 的进程角色、挂起等待和空闲回收思路，以本机 24C69 的签名、调用参数和像素格式校验 Windows 实现。

- **P1-1 启动角色**　Spotlight 保留 launchd 请求的角色 3 或 4，核验 24C69 签名、类别 14 和 no-container 权限。控制中心、蜂窝数据模式、飞行模式和个人热点四个 ExtensionKit 提供者按 APP_NONUI 处理，未指定角色时采用 3。解析线程、内存限额和插件容器，父进程和 Worker 分别检查角色与身份。上述后台进程均不获得前台授权。
- **P1-2 缩图与纹理**　共用 IOSurface 组件数组解码，支持 CoreVideo 在顶层写入 BGRA8 通道、位深、范围和采样信息，拒绝冲突或越界的描述。保留系统原有 ATX 格式，补齐 Metal 布局、页对齐、版本标记、初始化、分块双向复制、完成和只读零拷贝导入，核验释放回调。真实 24C69 CoreVideo 创建了与 Mercury 记录相同的 676 字节请求，293×633、行跨度 1216、分配量 778304，返回成功。ImageIO 的四组 ATX 往返含 1170×2532 全屏，红色和青色采样均匹配。
- **P1-3 挂起扩展回收**　受信 iDroid 会话按实时角色筛选已由 RunningBoard 管理、明确降到空闲优先级、已挂起且无保护断言的扩展。允许未登记 proc_dirty 的扩展参与，已登记的仍须 clean。按空闲时间、主机压力和重启历史限量回收。第 241 轮 Mercury PID 324 以 APP_DEFAULT 启动，随后切到角色 6，不能永久依据启动时的前台标记排除。角色、挂起和最终退出使用同一原子状态，恢复或重新进入前台使旧请求失效。
- **P1-4 事件等待**　将 Unicorn 和调度器两处 10 毫秒挂起轮询改为进程间自动复位事件。只在需要时以会话私有随机值和单调客体 PID 创建对象。最后一次恢复或回收请求唤醒工作进程，登记后复核状态，保留绝对执行截止时间。系统 Worker 由作业对象管理，未设期限时可以无限等待。仅有取消回调且无事件源的嵌入调用保留有界返回。
- **局部验证**　x64 优化宿主、普通和 arm64e 插件构建成功。签名负例、真实 Spotlight 和 16 个插件身份及容器、trust_ports 五种运行方式、Jetsam 专项和完整 native-memory 均通过。覆盖跨 Windows 进程等待、嵌套挂起、会话隔离、恢复与超时、1→6 角色变化和 40→0 优先级变化。GPU 14 项、system_gpu 和 system_gpu_panel 均通过。产物和日志位于 `build/p2/p1check` 与 `build/p2/atx-p1`。保留原有初始化与 Winsock 头文件顺序警告。
- **预览边界**　额外的原版 PosterBoard 预览探针在独立宿主中遇到 IOSurface 附件拒绝。仅在构建目录的隔离探针中用本地表面和系统图形代理复查。单倍预览为全红，双倍预览的目标为 96×48，原版调用提交的顶点只覆盖左上 48×24。ATX 编码前后中心像素均为 0xff1f0000，双倍预览未通过全红断言。未对固件或通用 Metal 坐标作补偿。未冷启动、未覆盖常规启动目录，实际主屏壁纸、重试次数及整机节省量尚未验收。

## 2026-12-30 16:33:16 UTC+08:00 · 修正 PosterBoard 多倍预览与独立宿主的 IOSurface 绑定

- **根因**　复查 24C69 的 PBFHomeScreenPreviewImageBuilder。上一轮隔离探针只设了 contentsScale，直接调用 _imageForView:。像素目标随倍率增大，根图层几何仍为 48×24 点。2× 覆盖 1152/4608，3× 覆盖 1152/10368。原版上层还会设置根 CALayer 的缩放矩阵和像素 frame，等待事务提交后才取图。新探针按这个顺序执行并 flush。已确认是探针遗漏调用前提，不能据此断言整机桌面也会裁切。保留固件、原版渲染方法、全局 Metal 坐标与系统图形代理的行为。
- **独立宿主**　原先独立应用将只携带表面编号和尺寸的绑定命令直接发给要求像素缓冲区的接口，导致附件被拒。现在由本任务的 IOSurfaceStore 校验格式、宽高、行距、偏移及锁状态，复用现有 GPU 客户端建立 BGRA 渲染目标。初次绑定及可写解锁时上传，CPU 锁读、快照或末次释放时按需读回。带行填充的表面按有效行复制，末次读回失败也清理目标。重复引用同一格式共用目标，同时绑定同一表面的线性与 sRGB 两种视图仍会被拒绝。没有新增进程或跨任务授权。
- **隔离验证**　x64 优化版 iuwp.exe 直接调用原版 PosterBoard 和 ImageIO。检查 UIImage 倍率、像素尺寸、四角、中心及全图覆盖。UIKit 和 ATX 两阶段均为 1× 1152/1152、2× 4608/4608、3× 10368/10368，另核看了 96×48 导出帧。GPU 15 项、trust_ports 默认套件、system_gpu、system_gpu_panel 均通过。覆盖 17×3、偏移 64、行距 128 的表面，包含锁冲突、失效编号、重复绑定、最终读回失败及重新绑定。构建保留原有初始化警告。
- **范围**　产物与逐倍率记录位于 `build/p2/previewfix`，含 `preview-2x.bmp` 和 `pixels.log`。未覆盖常规启动目录，按要求未冷启动。验证基于彩色测试视图，未验收实际壁纸或主屏界面。

## 2026-12-30 16:55:50 UTC+08:00 · 第 242 轮 RunningBoard 回复任务名与 launchd 断言修复

第 242 轮使用 41441f3，复用 var-220，离线 iDroid 配置。运行 162.207 秒，guest-abort，退出码 125，无首绘，未超时。复查 build/phase5a-all-242 的同一批记录，无另一次系统启动。

- **RunningBoard**　SpringBoard 27/28 在 27.stderr.log 第 34893、34921、34984 行已直接收到 PosterBoard 130/235 的消息。RunningBoard 的三个实例 21、132、136 均可由启动身份查询该任务，读取审计令牌也成功，但未直接收到目标消息，目标亦无前台授权。三次 XPC 回复分别在各自日志第 26208、8070、10125 行被 task-name-broker 拒绝，均为第一个 COPY_SEND 描述符返回 MACH_SEND_INVALID_RIGHT，随后 libxpc 在同一地址 0x1805b5034 陷入 BRK。
- **修复边界**　给已核验的 RunningBoard 增加一种后台任务名回复。仅用成功接收的原始请求头中一次性回复权，核对存活的 mobile 请求者、目标任务编号与完整审计代次。接收端只允许已核验的 SpringBoard，且须直接观察过该代目标并在交付时再次验证。无授权则保持死名。保留原有前台与普通转交规则，不新增前台身份、进程控制或内存访问权，无需改动会话桥协议。
- **launchd**　回收第三个 runningboardd 后，startup.stderr.log 第 111590 行显示 system_override(UINT64_MAX, 3) 返回 0x4e 即 ENOSYS。24C69 原版 launchd 的关机处理函数在 +0x1654c 发起该调用，错误分支在 +0x1656c 触发断言，与日志偏移 91500 一致。调用点能解释断言，不能单凭先后顺序认定是谁发起关机。
- **系统调用 454**　参考 [Apple XNU 的实现](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_overrides.c#L91-L121) 和 [标志定义](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/sys/kern_overrides.h#L36-L68)，仅允许由内核启动并核验通过的根用户 PID 1 /sbin/launchd。验证参数后只挂起调用的客体线程。有限等待按客体时钟换算，零和超长等待防止回绕，禁用标志不会提前唤醒已有调用。保留宿主取消和执行期限。CPU、I/O 和快速 Jetsam 仅作为客体提示记录，不改变 Windows 资源策略，尚未实现信号打断此等待。
- **验证**　先在修复前复现任务名拒绝，再验证 192 字节请求和 332 字节回复、一次性权利、未授权或未观察者、普通发送拒绝、换像失效与审计查询。trust_ports 默认、--service-bootstrap、--hybrid-notify、--boot-statuses、--suspension 均通过。native-memory --system-override 及全量回归通过，覆盖无权限和非法标志、6 倍时钟、长短等待、禁用与执行截止。x64 优化宿主构建通过，保留原有初始化及 Winsock 头顺序警告。产物在 build/p2/r242fix 和 build/p2/override242。未冷启动，尚未验收主屏首绘和整机稳定性。

## 2026-12-30 17:25:16 +08:00 第 243 轮主屏提前退出与不限时观察

- 第 243 轮三个 SpringBoard 实例在 BaseBoardUI 同一断点终止，launchd 提交重启并移除主屏任务。缓存目录已存在，mkdirat 却返回 ENOSPC。PosterBoard 创建 Application Support 目录也收到相同错误。原卷 v7 校验正常，结束时文件所有者记录达 8190/8192，扩展属性只用到 599 项。
- 把会话共享文件所有者表调整为 32768 项，扩展属性池独立保留 8192 项。按序列化格式计算最大持久化字节数，不更改 v7 格式或卷绑定。新卷记录超过旧上限后旧宿主不能直接加载，复测前的元数据副本保存在 build/p2/owner244/boot-memory-before.bin，仅供核查。
- 满表时在原有文件锁下探测已经固定的父目录中的目标。已有目录及排他创建返回 EEXIST，普通重开改用 FILE_OPEN 并继续核验权限。仅新建时回收确已失效的记录，无法分配则拒绝创建。
- phase5a 增加显式窗口模式 --unlimited，省略执行期限和指令预算，同时取消采集进程的超时。拒绝与显式执行预算混用，保留原有默认配置、进程数限制与正常关闭路径。
- x64 优化宿主构建、native-memory 全量测试及 88 项 phase5a 离线测试通过，覆盖跨旧容量和旧 6 MiB 限制的 v7 重载、满表重开与新建失败。构建保留原有警告。待用原数据卷验证主屏、壁纸和 RunningBoard。

## 2026-12-30 17:43:00 +08:00 · 第 244 轮壁纸快照交付修复

- 第 244 轮使用原数据卷不限时启动，250.56 秒产生首帧，344 秒左右图标补齐，实拍主屏背景仍黑。824 秒正常关窗，RunningBoard、SpringBoard 和 PosterBoard 均未因上一轮故障终止，元数据结束时为 9841 条文件记录。日志位于 D:/iUWP-build/phase5a-all-244，资源采样和截图在 build/merged244。
- Mercury PID 170 的 30 次构建都成功生成 Composite.atx，四项 kPaperboardIOSurface 属性共 120 次写入返回 ENOTSUP。第一次第 10551–10554 行失败，第 10647 行清理文件，第 10741 行才发出回复。SpringBoard PID 27 第 116685–116688 行查询得到 ENOENT。24C69 的 PosterUIFoundation 在 0x1b48a0cec 检查 saveUIImage:error: 的错误，进入清理分支，跳过正常归档和移动。
- 为方向、设备方向、缩放和快照版本追加 8、8、8、1 字节的四个键，沿用数据卷现有的所有者、文件身份、扩展属性读写和变更通知。仅允许经平台签名、标识、哈希和扩展类别校验的 mobile 壁纸渲染器写入自己的常规文件。保留 PosterBoard 原有缓存键的权限。文件跨目录移动后通过原身份读取，不延迟清理或伪造渲染结果。
- 保留旧键的编号和旧卷加载，仅在需要新属性时保存为 v8。旧宿主不能加载 v8 元数据，复测前的 v7 元数据单独留存在 build/p2/snapshot245/boot-memory-before.bin。x64 优化宿主构建及 native-memory 全量回归通过，覆盖原生系统调用写入、目录移动、异进程读取、错误身份、属性长度、版本边界与重载。待第 245 轮不限时复测。

## 2026-12-30 17:51:34 +08:00 · 第 245 轮补齐 SpringBoard 快照属性复制

- 原数据卷复测 220.44 秒首帧，230.6 秒截图已见五个图标，背景仍然纯黑。Mercury PID 161 的 14 次快照均成功写入四项属性，SpringBoard PID 26 成功读到 Composite.atx。它还需要在收到快照后更新方向并写入 RuntimeSnapshot，54 次 setxattr 和 4 次 fsetxattr 因写入方限制收到 EACCES。日志保存在 D:/iUWP-build/phase5a-all-245，采样和截图在 build/merged245。
- 复用已有 PosterDirectory::snapshotIssuer 精确核验 SpringBoard 身份，仅允许该主屏进程和既有的壁纸渲染器修改其拥有的常规文件的四项属性。验证路径替换、按描述符写入、按路径读回与伪造身份拒绝。x64 优化宿主及 native-memory 全量回归通过。
- 13 个留存的 Composite.atx 和主屏 RuntimeSnapshot 的有效块均为不透明纯黑。Mercury 管线创建成功，现有日志仅见上传贴图，尚未确认原始绘制缺失原因。文件交接和颜色需要分别验收。未替换任何客体图像、缓存或配置。

## 2026-12-30 18:53:49 UTC+08:00 · 对齐 iDroid 文件授权和 24C69 壁纸生成链路

- 第 246 轮黑图追踪到三个连续阻断点。原宿主将 ModelIO 的通用只读文件申请送入 Poster 专用授权，独立探针读不到网格。修正签发后，libusd_ms 找不到 /usr/lib/usd/usd 插件。补齐资源又暴露每次 384 MiB 的 PROT_NONE 地址预留被 256 MiB 上限拒绝。三项均在独立 ARM64 探针上复现。
- 参考旁边 iDroid 98d6e2f2 的 kernel/sandbox.h、sandbox.cpp、bsd.cpp 和 proc.cpp。实现 Sandbox 5/6/7 文件扩展、会话 HMAC、定向身份、重复兑换、单句柄撤销及 256 个活动句柄上限。定向令牌额外绑定审计版本。接入查询、容器分配、预期容器和换像重建，依据已核验的 DER 读取管理权限及临时绝对路径例外。保留固件只读限制、目录遍历和 ACL 检查，TCC、键盘与 Poster 专有交接继续走原验证。
- 系统固件清单增加 OS 卷 usr/lib/usd 下的 usd 和 libraries 两棵资源树。增量补入本机 build/home220/root 原先缺失的 365 个常规文件，共 7,768,089 字节，逐一核对 SHA-256。未复制顶层动态库链接。最小集 79 个 USD 插件文件的绘制与完整资源集一致。超出单次普通映射上限的私有匿名无权限区先记地址预算，按 mprotect 范围提交，保留普通可读写映射上限。
- 参考 iDroid 的 GPU 策略、PosterCache.java 和 tools/fwprep/cache.go。新增 full、apps、services 三档，默认 full。后两档用软件合成，按需同步 IOSurface。services 仅给符合身份的 Mercury 和 Collections 供应方 Metal。Windows 宿主没有 Camera2 ISP，apps 和 services 不给相机服务 Metal。旧 CPU 合成开关仍有效。
- 按 24C69 实际方法和寄存器重新定位标准色域、软件合成 PNG 及无 Metal 时的 UIKit 图层预览。无 Metal 旧探针在构造选项字典时因命令队列为空退出 125。只在缓存 UUID 和原始页 SHA-256 匹配时生成进程私有执行页，保留共享缓存和磁盘原文。离线验证格式开关、PNG 分支、变化页拒绝、复读原页及无 Metal 的 1×、2×、3× 五色覆盖。
- iDroid 启动准备在数据卷锁内按格式和文件内容备份需重建的 scratch 缓存。对第 246 轮特定黑图仅在 Mercury 文件身份和摘要匹配时处理，保护普通黑色壁纸与已有备份。此次仅在合成测试目录验证迁移，未处理 build/phase5a-var-220，未执行冷启动。
- x64 优化宿主与原生内存全量回归通过，保留 4 条已有编译警告。签名与 GPU 面板测试、208 项 Python 离线测试、27 项固件清单测试、Metal 预览和 ATX 往返均通过。默认 iNT/build/iuwp.exe 已更新，旧 exe 和 pdb 备份到 build/p2/graphics247/before。
- 使用 iNT/tests/mercury.py 和本机已解包固件，原版 Apple ModelIO 加载 6 个网格，Celosia 使用固件着色器和 7 张纹理完成 6 次索引绘制及 2× MSAA 解析。固定场景的客体回读与 BMP 均有 64,067 / 153,600 个彩色像素，24,890 种彩色值。--preview-only 无 Metal 预览三档分别完整覆盖 1,152、4,608 和 10,368 像素。结果在 build/p2/graphics247/mercury 与 preview。整机主屏壁纸交付、资源占用和启动耗时仍待实机验证。

## 2026-12-30 19:22:39 UTC+08:00 · 修复 Mercury 壁纸空纹理槽引起的整批绘制拒绝

- 复查第 247 轮的 workers/160.stderr.log 第 6297、9995–10029 行与 178.stderr.log 第 9755–9779 行。两个 Mercury 实例均读到 petal-dark.png，绘制时只绑定 5、0 至 4 号槽。旧插件在第一个网格就拒绝 slot=11，连续六次后编码器为 ended=1 invalid=1，提交返回 status=5。按相邻的 24 MHz 客体时钟采样，160 提交失败约 6.42 个客体秒后才收到 RunningBoard 的 scene-create 看门狗终止请求。保留看门狗和计时逻辑，因果关系仍待整机验证。
- 对照 24C69 MercuryPosterExtension 的 +0xe67e4 至 +0xe6838 与 default.metallib 的 celosia::fragmentShader。fragment buffer 7 中 sceneData 偏移 80 的 darkMode 大于零时仅第五个网格绑定 darkTex，第六个显式清空。着色器以 air.is_null_texture_2d 判断空槽，使用内置采样器。旧探针对六个网格都绑定 11，绕开了实际失败分支。
- 参考旁边 iDroid 98d6e2f2 的 gpu/patches/metal2vulkan/series 第 13 项，其运行时支持原生空描述符或占用状态保护。核对本地 graphics/vgpu/bridge/draw.rs 的反射、绑定和分段逻辑。反射仅列出可能访问的纹理。iNT 的 recordDraw 现在只打包已绑定的纹理，保留空槽，由现有后端处理解绑及分段。没有生成替代图、硬编码应用或槽号。真实纹理的设备、用途、格式、反馈和容量校验及提交检查保留。
- 更新 iNT/tests/mercury.py 和 petals.m，默认按浅色路径绑定，--dark-texture 覆盖第五个网格绑定后第六个清空，--phone-surface 以 1170×2532、每行 4864 字节的 BGRA IOSurface 接收 2× MSAA 解析结果。使用固件原始网格与着色器、固定视角和配色，核对六次绘制、提交完成、客体回读与窗口 BMP。另在 metalpass 加入同一编码器内绑定、清空、再绑定的逐像素回归。
- 在 build/p2/wall248/actual-old 和 actual-updated 中用同一宿主、WSM DLL 与同一份探针二进制，仅更换系统 GPU 插件。第 247 轮原件复现六次 slot=11 拒绝和一次编码器拒绝，探针退出 18。新插件六次绘制成功，命令状态 4，退出 0。全尺寸浅色 1,231,952 个彩色像素，深色 1,231,916 个，总计均为 2,962,440 像素。新系统插件与独立编译插件的浅色 BMP 逐字节一致。普通分辨率两种绑定路径、PosterBoard 1× 至 3× CPU 预览、系统插件载入及 15 项 GPU 测试通过。
- 已重建 iNT/build/Runtime 下系统和独立 GPU 插件。未执行冷启动，未触碰第 247 轮留存运行目录或正式数据卷。新快照生成、交付及 SpringBoard 最终显示尚未验证。

## 2026-12-30 20:01:57 UTC+08:00 · 修复 QuartzCore 表面提交回包丢失引起的 Mercury 场景创建超时

- 对照第 248 轮的三组收发。159.stderr.log 第 9976 行命令完成，第 10072–10075 行创建 IOSurface 端口、发送 120 字节的 0x9c42，主线程在 1df03 无超时等待。176 和 187 分别于第 10037–10038、10051–10052 行进入同一等待。backboardd 的 30.stderr.log 第 112327、121507、125645 行确认来源、接收共享表面且导入成功。第 112331、121511、125649 行向一次性端口发送 28 字节回复，全部返回 MACH_SEND_INVALID_HEADER (0x10000010)。三个等待都没有恢复，21.stderr.log 第 79066、89589 行记录两次 scene-create 终止，第三个实例在关窗时仍在等。第 246 轮走无同步回复的提交，随后才进入专用快照授权和 Composite.atx 写入。第 248 轮阻塞在授权及文件生成之前。
- 对照旁边 iDroid 98d6e2f2 的 kernel/ipc.cpp 第 1820–1825 和 2191–2198 行。空 local name 不转移下一条回复权，复制给接收方时清除空名称的 disposition。原版回复头 0x80131112 经凭证校验后为 0x80001112。旧 iNT 仅接受普通 0x1112 的带类型空端口。现仅对系统会话、真实一次性目的权、空 local name 且类型为 MOVE_SEND 的复杂回复按同一语义规范化，保留复杂消息体及所有描述符校验。共享和进程内路径均收到 0x80001200，不制造端口。旧的简单回复 ABI 与 WSM 原始报文校验不变。未硬编码服务名、PID、消息 ID 或超时，未绕过看门狗和授权。
- 同时核对 24C69 IOSurfaceClientSetPurgeable 与 iDroid kernel/iosurface.cpp。导入后 selector 20 曾报不支持，backboardd 仍继续发回确认，因此独立处理此差异。实现双标量输入和旧状态返回，私有和共享表面支持非易失、可回收及查询（0、1、3）。共享状态存于宿主头，别名通过原子操作同步，不丢弃像素或更改 GPU 所有权。明确要求丢弃内容的 2 仍返回不支持。原日志未记录此调用的第二个标量。
- 以第 248 轮相同桥库在隔离目录重放，旧 ports.hpp 对合法 28 字节回复复现 0x10000010，记录见 build/p2/scene249/old-replay/proof.log。新测试在两种像素格式下通过真实会话 IPC 传递 IOSurface，先让发送方单独登记无超时等待，回包后恰好恢复一次。错误凭证、非空端口、描述符计数错误及截短报文不消耗一次性权利，重复发送被拒。进程内带描述符测试和普通模式拒绝测试也通过。
- x64 宿主、原生内存及文件扩展授权、临时快照包交付和四项属性读写、五组 trust_ports、8 项缓存测试、原固件快照策略及 15 项 GPU 测试通过。1170×2532 浅色和深色独立绘制结果与第 248 轮修复后的离线样本逐字节一致。默认 iNT/build 的旧桥库在 seedLaunchImage 校验失败，已备份至 build/p2/scene249/default-backup，替换为与第 248 轮相同的 core/ipc/target/release 配套 DLL 和会话程序，更新宿主及端口测试程序后复验通过。构建仍有原有的初始化和头文件顺序警告。
- 本轮只做离线验证，保留正式数据卷和之前各轮运行目录。未做冷启动，仍须通过整机验证场景完成、实际快照生成和 SpringBoard 最终显示。

## 2026-12-30 20:36:41 UTC+08:00 · 整理 WSUAP 项目首页与系统模式使用指南

- 按首次运行、理解架构、启动系统和独立应用的顺序重写 readme.md。用流程图说明 wsapple.ps1 的四个入口、两个宿主及共用模块，保留各阶段的复测命令和开发资料。
- 将第 249 轮的 build/merged249/screen-069.bmp 无损转存为 docs/images/ios-system-mode-24c69.png，核对 390×844 全部像素一致。首页并列展示本机 SpringBoard、Mercury 壁纸与上游 WSM 的 macOS 登录画面，分别标注来源和验证范围。
- 新增 docs/ios-system-mode.md，按 D27AP 24C69 说明会话桥和图形插件构建、系统根与数据卷分离、固件分批提取、服务补充和主屏资源检查。区分默认 iDroid 配置与完整服务卷。
- 使用现有产物运行 iOS hello 和 WSM 三后端示例，核对退出码与输出。在 build/readme-check/taplamp 独立样例库中安装并列出 TapLamp。现有 24C69 系统根通过 --check-system 和六项文件检查。检查 59 处文档链接与图片引用、14 个 PowerShell 代码块语法，模拟提取参数分批。未重新提取 IPSW、构建或冷启动，未更改 system-mode-v0.1.0 标签。

## 2026-12-30 20:40:35 UTC+08:00 · 更正 WSUAP 项目名称

- 将首页标题、项目简介和上一条首页更新记录中的名称统一为 WSUAP。保留实际使用的 wsapple.ps1、wsapple.exe 和 Cargo 包名 wsapple，确保示例命令与仓库一致。

## 2026-12-30 20:45:54 UTC+08:00 · WSUAP Windows 启动器

- 新增 x64 WinUI 3 启动器，根构建入口为 ./build.ps1 -Launcher。复用 iNT、UIKit、会话桥、系统 GPU 插件和固件提取工具，界面单独编译使用 Visual Studio MSBuild。项目首页链接到 launcher/README.md。
- 首次引导支持从 Apple CDN 续传 D27AP 24C69 IPSW，校验固定长度与 SHA-256，可更换存储位置、导入本地同版镜像或已准备的系统目录。分批提取、检查系统再发布新目录，失败时清理暂存目录。真实首轮安装发现 8 个已登记的程序不在恢复卷上，增加仅对完整 24C69/D27AP 安装显式启用的缺项清单，保留原工具默认严格检查。
- 系统模式调用 wsapple.ps1 和 iDroid，按系统路径隔离数据。应用模式复用原管理器的应用库和 ipa.py，支持图标、搜索、安装、确认更新、独立窗口启动及归档卸载。
- 本机 Release 构建和 WinUI 自动化测试通过。真实 CDN 下载暂停并续传至约 298 MB，另用本地完整镜像核对哈希。第二轮全新安装检查了 1940 项注册、1926 个可执行路径，辅助文件可用 18196/18284。通过 --check-system、iDroid 数据准备和新目录应用库回归，固件工具 28 项测试通过。验证后清理隔离提取副本及下载分片，保留既有系统、镜像和用户应用。
- 既有系统目录实测 TapLamp 独立窗口和系统模式窗口启动、关闭。未等到 SpringBoard 主屏加载，未全量重下镜像，未从零重建整套原生依赖。

## 2026-12-30 20:52:15 +08:00 · README 项目标志

- 采用方案 I，用黑色 PC 显示器中的橙色笑脸窗口表达在电脑上运行应用的含义，避免直接使用 Apple 和 Windows 徽标。
- 将原图保存到 docs/images/wsuap-logo.png，在 README 标题下居中显示，宽度为 200 像素，并添加中文替代文本。

## 2026-12-30 20:54:43 +08:00 · 启动器 Logo 选择

- 在 WinUI 启动器的公共页头加入 Logo 预览与切换入口，让首次安装及各启动模式都能使用。保留笑脸窗口为默认项，新增用户提供的复古电脑、活力手机和蓝绿立方三张原图。
- 沿用仓库 docs/images 目录和启动器用户配置目录，仅保存候选标识到 logo.txt，未知选项回退到默认图。选择仅影响客户端页头，不改变 README 或程序文件图标。
- 已核对三张附件与入库文件的 SHA-256。launcher/build.ps1 Release 构建通过，launcher/test.ps1 用独立配置验证默认项、逐项切换、重启恢复与切回默认项。

## 2026-12-30 21:06:58 UTC+08:00 · WinUI 3 界面与 WSUAP 应用图标

- 参考 Microsoft Learn 的 Windows 响应式布局断点，用 WinUI 标题、正文、主题色和原生图标区分页面、操作与说明。首次引导和模式选择在宽窗口并排显示，窄窗口顺序排列。应用库工具栏随宽度换行，提供标题层级、操作名称和状态通知。
- 沿用四款项目原图。选择器改为两列弹层，选择后同步页头和窗口图标。构建阶段生成 10 档 Windows ICO，程序文件使用默认笑脸窗口。保留原先的 logo.txt 和应用库配置。
- 复测发现恢复系统时在 Loaded 内立即启动宿主检查会间歇退出。改为窗口加载后排队执行，已有配置连续启动 16 次正常。修复 ScrollViewer 内固定最大宽度导致设置按钮被裁切的问题，按实际宽度计算居中留白。
- Release 构建通过。复查 480、1040、1120、1200、1350 像素窗口的布局与按钮边界，查看首次引导及模式选择截图。隔离配置下执行 launcher/test.ps1，首次引导、逐项切换标志、重启恢复、TapLamp 安装更新、搜索与归档卸载均通过。未单独验证深色和高对比度模式。

## 2026-12-30 22:27:23 UTC+08:00 · 归档 Phase 5A iOS 规划并同步系统模式版本标签

- 将《Phase 5A iOS 完整启动与功能优先级》和《Phase 5A iOS 开发阶段、依赖与验收清单》按原文纳入版本管理，保留当时的基线、开发依赖和验收条件。
- 本次同步范围为 main 和现有的 system-mode-v0.1.0 附注标签。标签继续指向第 249 轮验证的 fc0eaa9，另外四个本地基线和备份标签不推送。

## 2026-12-27 18:08:19 UTC+08:00 · Compare Phigros readback and shared presentation

Ran four offline iOS sessions in ABBA order with a fixed host, guest plug-in and profile. Isolated the existing readback path by omitting the optional scanout export in a test bridge. Recorded interval statistics and frame counters in docs/ios-frame-profile.md and docs/ios-phigros-scanout-2ba20eb.csv. No shipping code changed.

The 光 HD 7 chart rose from 42.90 to 75.46 host paints/s. All 4,531 sampled shared chart frames used D3D12 with zero readback. Each shared run had one D2D frame with a full read during the selection-to-chart transition. Checked all four logs for queue tickets, readbacks, paint backends and scene signatures.

## 2026-12-27 18:11:12 UTC+08:00 · Select ARM64 execution at the host boundary

iNT now makes a single backend decision before guest initialization. Windows x64 keeps translation. On Windows ARM64 the combined host prefers a native thread for trusted freestanding programs and retains translation for dyld, shared caches, ARM64e, service, window and budget requirements. An explicit backend request can reject the launch. No guest is replayed after it starts. The scheduler check moved from a build flag to a runtime capability because both engines now share the Darwin process code. Sectionless single-RX images can describe their entry with LC_MAIN.

WSM now builds an ARM64 CLI without the x64 Dynarmic dependency. The shared Mach-O parser, WSM VFS, VM loader and argument stack feed an ARM64 machine with a read-only image. Eligible integer blocks execute directly with writable pages converted to executable read-only pages before use. Checked steps handle memory, branches, protected registers and SVC. WSM currently accepts a single RX segment and a limited instruction set. Full macOS dyld and the iOS UIKit path remain outside the native subset.

Validated on Windows x64 and the Windows 11 ARM64 Parallels VM. The shared suite passed both host CLIs and both launcher routes, including task_self, write, exit 37 and rejection of an x86_64 image. WSM execution tests passed 10/10 on x64 and 11/11 on ARM64, including argv and LC_MAIN return. The iNT module check, 26 launcher tests and x64 offline ARM64 checks passed. ARM64 automatic and explicit native selection passed. Both native paths passed 7/8 guest cases. The shared-memory entry test returned 131 because native page aliases are unavailable. Explicit ARM64 translation still crashes on hello with 0xC0000005. No Phase 5B window pass is claimed.

## 2026-12-27 18:52:17 UTC+08:00 · Run the Phase 5B iOS app pair on native Windows ARM64

Added the standalone `./iNT/build.ps1 -NativeArm64` path for the ARM64 host and UIKit runtime. Windows ARM64 Phase 5B now selects this host and checks each new window trace for native execution. Windows x64 continues to use translation. The combined host keeps its existing selection rules.

The native backend enters dyld on a Windows stack, reserves shared cache addresses before allocating fibers and services lazy page faults through the Darwin process. Fibers share live stack bounds so a deferred Mach receive can complete on a different thread. System register reads, tagged data accesses and guest pointer authentication use host exception handling. The loader and instruction handler share a process-private HMAC model for active authentication keys. Hardware PAC signatures are not portable to this model. Limiting cache instruction handling to Mach-O code sections preserved Swift metadata. Copying original instructions before remapping preserved the source instruction at each new address. The WSM probe now shares the authentication decoder and has an unambiguous memory class name.

Fixed UTF-8 shortcut metadata under OEM consoles and extended-length cleanup of nested Windows saved-state paths. The first full run exposed a Windows fiber stack overlapping the lazy cache. After reserving the cache up front, ten Foundation launches passed. A second full run of `integration/ios_windows.py --require-native` on the Parallels Windows 11 ARM64 machine with iOS 27.3 24C69 d27ap exited 0. All five app windows reported native execution. Calculator history, isolation, two temporary homes, three shortcut restores and FileManager cancel and UTF-8 save passed. The disposable workspace was removed. Local evidence is in `.local/native-phase5b`. The suite used the -O1 standalone host recorded in docs/phase5b-ios.md. Both that binary and the separate -O2 release build are ARM64 PE images built without Unicorn sources or libraries.

Also passed the shared suite, 18 Rust launcher tests (one ignored), 26 Python launcher tests, module checks, native memory regression tests, WSM probe and combined backend compilation, dispatch, condition and ARM64e chained calls, return signature damage and tagged data signature checks. The standalone scheduler is cooperative. The separate pthread spin-loop probe timed out. Shared-memory aliases, system boot, networking and instruction budgets remain outside this path. Only trusted applications should run in the shared host address space.

## 2026-12-27 19:37:17 UTC+08:00 · Preempt busy pthreads and measure ARM64 iOS startup

Reproduced the timeout when the first Darwin pthread spun in guest code and never returned to the scheduler. The host waiter now checks for a stalled scheduling turn with queued peers. It samples the execution thread and applies a one-shot guard to a private executable guest page. The exception handler identifies the guarded page by the fault address, saves the fiber context and lets the scheduler run another thread. Resumption preserves the interrupted instruction and flags. This remains a single execution thread with best-effort time slicing.

Expose paused fiber registers to Mach, commit the guest stack before use and pass the actual main fiber stack top to dyld. This handles large guest frames without Windows stack probes and keeps Unity stack scanning inside its stack. Reserve free shared cache extents around existing host allocations and reject collisions on pages actually needed by the guest.

Added QPC measurements for host entry and first visible paint, shortcut timing checks and a direct trusted bundle runner with screenshots. Tested on Apple M2, 4 GB, Windows 11 26H2, Parallels Desktop with iPhone14,7 iOS 27.3 24C69. The standalone ARM64 host ran without Unicorn. Create/join and condition firmware tests passed, including distinct thread ports and suspended state. The busy-wait fixture passed 20/20 repeated launches. Dispatch and condition probes also passed. Local checks covered the shared suite, modules, native memory, 26 launcher tests and 13 activation tests.

Phase 5B passed with five native windows, three restores, Calculator history isolation and temporary cleanup, and FileManager cancel and UTF-8 save. Host entry to first paint took 46.78 s for Calculator and 95.58 s for FileManager. Phigros ran offline with process-local ARM64 Mesa Lavapipe and the reims bridge. First paint was black at 118.23 s, logos were first sampled at 120.46 s and a later capture reached Touch to start. Asset provider and FMOD errors remain. Gameplay and audio were not verified. See docs/phase5b-ios.md for methods and .local/arm64-startup for local evidence.

## 2026-12-27 21:20:19 UTC+08:00 · Optimize native ARM64 startup and checkpoint the development machine

Profiled Calculator with temporary counters. Windows handled 17.87 million exceptions from startup through close, dominated by pointer operations. Eliminated identity transform traps for the plain dyld ABI and loaded the current Darwin thread pointer from a verified TLS slot with fallback. Cached repeated data key B signature bits per signer while retaining the complete comparison. Cached hot instruction lookups and invalidated them on unmap. A diagnostic run before the lookup change recorded 13.06 million handler entries.

Added tests for both ABIs, invalid encodings, remapping, signature checks and ARM64 thread-pointer loads. A fixed synthetic test address collided with a host allocation once on x64. The fixture now selects a free region with VirtualQuery. Native memory tests passed on x64 and ARM64. Shared tests, 13 activation tests, ARM64 pthread create/join and condition tests passed.

Retested on Apple M2, 4 GB, Windows 11 26H2, Parallels Desktop with iOS 27.3 build 24C69 and the standalone native host without Unicorn. Phase 5B returned 0. Calculator improved from 46.78 to 33.87 s and FileManager from 95.58 to 62.33 s. Phigros black first paint improved from 118.23 to 71.27 s. The first matching logo capture improved from 120.46 to 72.48 s. The VM SSH connection timed out at handoff. Final Phigros exit and title capture remain unverified. See docs/phase5b-ios.md for the full comparison and resume steps. Partial local evidence is under .local/arm64-startup/optimized.

## 2026-12-28 22:25:14 UTC+08:00 · Render queued iOS drawables into shared D3D12 resources

Added pinned Vulkan dependency patches for D3D12 image import and Win32 timeline semaphores. Render eligible final passes into a leased resource, detach the guest backing before later writes, preserve LOAD with a GPU copy and signal the shared fence before the window queues its wait. Keep the worker completion path for Metal callbacks, use three DXGI buffers and retain the D3D11 compatibility path. Enable queued presentation with guest IUWP_PIPELINED=1. Added direct GPU timing to the frame analyzer.

Built the Windows x64 host and release bridge. All nine GPU tests and ten frame analysis tests passed. The panel integration test passed with the updated and prior bridges, including retained pixels, LOAD, failed submissions and CPU fallback. Verified both patches against the pinned indexes.

Four Phigros runs yielded 73.16 to 72.85 chart paints/s and 24.14 to 20.64 ms P99. The reduced time to EndPaint does not measure input or screen latency. A separate final build run had 2,088 direct D3D12 chart frames without readback. One transition readback persisted per run. See docs/ios-frame-profile.md and docs/ios-phigros-d3d12-direct.csv.

## 2026-12-30 21:08:32 UTC+08:00 · Open iOS IPAs with application-scoped services

Added `ipa open` for one-step installation and launch on a prepared iOS system. The launcher fingerprints the archive so an unchanged package keeps its installation, private data and version-bound grants. It selects the presenter, reads group entitlements and scans ARM64 load commands and imports in the app and bundled frameworks. This catches requests originating in a dynamically loaded engine. Single-group inference stays inside the application's own data volume.

Installed app launches and direct IPA launches reuse WSM's demand queue and process supervision. Each validated application XPC bundle gets a private listener, its own temporary home and no network access. A detected guest clipboard can answer UIKit requests without a Windows transfer grant. Only queued requests start workers. The selected system's existing trust and Keychain providers remain in place. Added bounded, deduplicated service lookup diagnostics, GPU bridge selection and an explicit diagnostic mode for the original notification worker. Included the scanner in portable packaging and documented setup in iNT/docs/APPLICATION_SERVICES.md.

Built the Windows x64 host with four existing warnings. All 44 IPA tests including the large Phigros install, 22 catalog tests and three isolated clipboard tests passed. A separate ARM64 IPA probe declared two listeners. Only the requested one started and the client verified replies and out-of-line memory. A guest board handled two writes through a single worker and rejected desktop transfer without a grant.

Tested offline on the local iOS 27.3 (24C69) runtime. The railway app opened and closed twice on an isolated desktop. Phigros 4.2.0 produced a nonuniform 1920 x 1200 Metal capture after raising the scripted instruction budget. A separate window run recorded 201 D3D12 paints and closed normally. These are startup checks. Telegram 13.5.1 stopped before first paint on an ARM64 breakpoint with or without the GPU bridge. The original notification service registered but the client timed out after 12 seconds waiting for a reply, so the normal launcher keeps it off. No firmware, app packages or machine-specific paths are committed.

## 2026-12-30 21:59:44 UTC+08:00 · Start the original iOS notification service on demand and launch Telegram

The application catalog now registers the original notification listener on Windows x64 for UIKit and clients with notification imports. The first queued request starts the worker. The launcher verifies the original launchd job and supports a separately configured firmware source for sparse installations only when the build and dyld cache UUID match. Explicit enable and disable switches remain available. Removed the diagnostic 30-second application limit.

The original daemon waited for its event-publisher snapshot before opening its Mach channel. An application catalog has no subscribed launchd jobs, so it returns a complete empty snapshot for the notification stream. The worker now tracks exit events for actual WSM senders and shares notification counters through a session-owned file. Clients have read-only access. This keeps the original daemon responsible for registration, state and delivery.

Application Mode now loads file and bundle Metal libraries through the existing AIR path. It exposes the virtual key store's data state and lets SecTask inspect the current image's own DER declarations without assigning platform credentials. HW_AVAILCPU reports the active virtual CPU count used by the commpage. When RunningBoard returns an inert current process, UIKit can construct a local instance using the guest identity and kernel audit token. FrontBoard recognizes the numeric system-service protocol and distinguishes valid one-way sends from synchronous unsupported operations. No application identifier or crash address selects this behavior.

Verified offline on Windows 10 x64 with iOS 27.3 (24C69). Rebuilt the phase 3 bridge, translated host and guest libraries. The original notifyd registration, revocation during cold start and two-client roundtrip probes passed, including unauthorized lookup denial, state exchange, notification receipt, cancellation and worker retirement. The private ARM64 XPC probe, clipboard tests, native port, XPC wire, code-signing and ARM64 sysctl checks passed. The real IPA smoke test is opt-in via WSAPPLE_TELEGRAM_IPA. It checks initial onscreen content after ten frames and the lifetime of one original notification worker.

Telegram 13.5.1 reached its welcome screen on a clean installation with automatic discovery. The first Start Messaging transition can still leave the phone graphic and button visible without the input fields. Reopening the same installation displayed the full phone form and a test digit enabled Continue. No number was submitted. The local OpenGL ES intro, remote push, iCloud, network login and long-running messaging remain unverified or unavailable.

The final isolated run passed all 45 IPA tests with both local IPA fixtures, all 23 catalog tests and all three clipboard checks. The sparse application root used a matching service directory selected through the local cache configuration.

## 2026-12-30 22:20:44 UTC+08:00 · Fix first-launch phone entry in the iOS UIKit bridge

Telegram 13.5.1 waits for a positive input height before revealing the phone form on its animated onboarding path. Standalone UIKit accepted desktop keystrokes but had no remote keyboard surface to report. Reopening skipped the affected transition.

The bridge now follows the key window's first responder, provides a numeric keypad for numeric and phone keyboard types, and leaves custom input views alone. The keypad publishes its screen, frame, duration and animation notifications as it moves. Keyboard hit testing precedes application window hit testing inside the panel. Taps use the same responder editing path as physical keys. No bundle ID checks or changes to the IPA are involved.

The opt-in WSAPPLE_TELEGRAM_IPA test uses a fresh installation on an isolated Windows desktop. It clicks the welcome button once, checks the phone form, taps a digit, clears it with backspace and sends a desktop digit. It verifies visible text and the Continue button state without submitting a number.

The final bridge passed three independent clean Telegram first-entry runs offline, including one in the IPA suite. The suite passed 45 tests and skipped the optional Phigros fixture. SMS verification and network sign-in were outside this test.

## 2026-12-30 22:55:18 UTC+08:00 · Integrate application startup and native execution with System Mode and the launcher

Resolved 21 conflicted files. Kept the automatic CPU backend selection and the system worker's optional executable buffer release. Combined process exit tracking with exec versions. Preserved the send-once operations at 16–18 and assigned peer liveness to 19 in both IPC implementations. The export table resolves both notification memory and section cloning.

Kept D3D12 fence signaling and direct scanout alongside sRGB views, MSAA resolve targets and capture completion. Kept the Metal AIR loading path for both forms of the guest GPU bundle. DXGI patch files use LF so Git can apply them to the pinned dependencies on Windows. Preserved the WinUI and native ARM64 build options, launcher commands, tests and both sets of project notes.

Built the x64 host, standalone ARM64 host, WSM probe object, UIKit, both GPU bundles, Vulkan bridge, IPC runtime and desktop library. Checked five PowerShell entry points. Passed 55 IPC and 47 bridge tests, native memory and port tests, original notifyd roundtrip and cleanup, both system GPU integration tests, 23 catalog tests, 6 icon tests and the module check. The panel reported D3D12 with zero upload bytes before and after CPU fallback. Telegram 13.5.1 passed clean startup and first-entry editing offline. ARM64 was cross-compiled only.

All 46 IPA cases passed across two runs. The first covered 45 cases. After compressing local build artifacts to free disk space, the separate Phigros 4.2.0 install check passed. No game performance or online sign-in claims were tested.

## 2026-12-30 22:55:30 UTC+08:00 · Include the latest Phase 5A planning documents

Integrated the two planning documents from 8a90247 and preserved both branches' walkthrough entries. Verified that the additional merge changes only Markdown files and leaves the tested source tree intact.

## 2026-12-30 21:57:00 +08:00 | Phase 5B legacy application windows

LangEasyLexis 5.11.14 reached UIKit activation but timed out twice after 180 seconds. Its application delegate owned a visible window with a root controller, no scene and no key status. UIKit listed no application windows, so the bridge could neither paint nor dispatch input.

When key-window lookup fails, a legacy app without a scene manifest can now attach its visible main-screen delegate window to the sole active window scene. The bridge leaves existing application windows and visible scene windows alone. UIKit handles layout and key status. No app identifiers or display dimensions are required in the fix.

The new firmware test creates a legacy window and checks that a tap changes its rendered color at 125% scale. With the original snapshot code it exceeded the 45-second budget. With the fix it passed in 4.49 seconds. The application display link, scroll paging and page controller paging tests also passed.

Two offline temporary launches through wsapple window on iOS 27.3 (24C69), Windows x64 translation, reached first paint in 20.33 and 21.30 seconds from host entry. Both displayed the privacy prompt. Dragging scrolled its text. Consent, sign-in and subsequent screens were left untested. These runs used the local host and a rebuilt UIKit bridge with pre-existing workspace changes. Only the window fix, fixture, test and this entry belong to this commit.

## 2026-12-30 22:15:31 +08:00 | Phase 5B guest vocabulary study and pronunciation

In an isolated online guest profile, accepted the requested prompt, dismissed the age chooser, opened visitor mode and selected free study in the 2,173-word CET-4 core book. After one learned word a restart retained 1/10 and 2,172 remaining. The first recognition group finished with ten correct and zero incorrect. Opening spelling then stopped in FrontBoard at +0x6a9d8, tracked separately.

AudioQueueServer lookup failed and AVAudioPlayer returned false for both prepare and play on real pronunciation data. Added a fallback for short, non-looping, in-memory mono/stereo clips. AudioToolbox decodes to stereo float PCM, the existing Windows endpoint accepts bounded writes and the main queue delivers completion. This path uses one endpoint and does not mix overlapping players. Automatic and manual playback of forum submitted 47,232 and 49,536 frames at 48 kHz with nonzero PCM and zero empty refills. No subjective sound-quality check.

Added an SDK-free mono WAV test for stop, replay, PCM and delegate completion. All three audio tests and the legacy window, display link, scroll and page controller firmware tests passed on iOS 27.3 (24C69).

## 2026-12-30 22:21:54 +08:00 | Directory synchronization for SQLite journals

LangEasyLexis logged sqlite3_step disk I/O errors immediately after unlinking a multi-database journal and syncing its read-only parent descriptor. Files::sync rejected every directory. Reopen the validated data directory by its handle with an empty relative NT name and only the rights needed for a synchronous flush. Preserve the guest descriptor, reject read-only mounts and propagate host failures.

The inbox regression renames a directory while open, syncs the same object and checks that a closed descriptor fails. It passed. The previous run recorded 63 rejected syncs and 11 disk I/O errors. After rebuilding the x64 host, startup and the first home screen recorded 80 successful syncs with no such errors.

## 2026-12-30 22:23:54 +08:00 | Windows x64 CI and release

Added a GitHub Actions workflow for pull requests, main pushes, manual builds and numeric vMAJOR.MINOR.PATCH tags. Reuse the root All -Test build so both runtime suites and the shared ABI check run without private firmware. A separate tag-only job verifies the downloaded SHA-256 checksum and publishes those same bytes. Only that job requests contents write access. The ARM64 graphics workflow remains separate.

Added tools/package-windows.ps1 and docs/windows-release.md. The ZIP uses explicit paths to preserve launcher dependencies while excluding private data and unrelated build outputs. The script extracts the ZIP and exercises both hosts, launcher routing and a synthetic IPA install before exporting the archive and checksum.

Validated with actionlint 1.7.7 and local existing binaries. The extracted shared matrix, IPA install, hello exit 42, WSM self-test and sha256sum passed. Missing inputs produced a nonzero exit without a published ZIP. A clean hosted build and the GitHub release step have not been run.

## 2026-12-30 22:29:59 +08:00 | Phase 5B spelling and persisted progress

The first spelling screen stopped at FrontBoard +0x6a9d8 when the keyboard appeared. Ported only the UIKit process-handle repair and task_info declaration from phase5b-ios commit f3a4295. If RunningBoard has a disconnected current handle, preserve its identity and construct a local process instance using the validated guest task audit token. Leave a live handle untouched.

Rebuilt the x64 host and UIKit runtime from this branch. Entered spelling again after completing a second recognition group. All eight eligible words accepted keyboard input and Return. The summary listed eight scheduled reviews and three familiar words, with 21 learned today. After closing normally and restarting, Learn showed 2,152 remaining out of 2,173. In the completed session 49 clips submitted nonzero PCM and 1,121 sync calls succeeded without the SQLite disk I/O error. The three audio and four UIKit firmware checks passed again. Evidence stays local in .local/lexis-fix. The isolated LexisStudy visitor profile retains the test progress.

## 2026-12-30 23:36:15 UTC+08:00 · Merge Phase 5B legacy window, audio and journal fixes into main

Merged e0745ad and its Windows release tooling. Retained kqueue and global dispatch queue symbols in the SDK-free test imports and preserved the existing system and application documentation. Verified that the original notifyd and Telegram keyboard commits f3a4295 and f345366 are already ancestors. The current-process handle repair from the fix branch matches the existing UIKit implementation.

## 2026-12-30 23:49:51 UTC+08:00 · Select the sole private app group and adapt iOS launcher windows to scene orientation

Application library launches now honor saved group choices and otherwise use the sole declared private group for the process. Multiple groups still require a choice. Read verified phone Info.plist metadata for initial orientation and follow consecutive drawable frames to handle changes. Keep native guest coordinates portrait so landscape scenes do not rotate twice. Explicit sizes and system boot remain independent. Build WinUI with dotnet and resolve the MSIX tasks through a pinned NuGet dependency.

Verified Telegram Phase 5B commits f3a4295 and f345366 in main alongside the LangEasyLexis merge. On Windows x64, 24 catalog, 46 IPA, 6 icon, 1 legacy delegate and 3 audio tests passed, plus launcher library checks. With a fresh WinUI profile Telegram 13.5.1 received its private group and accepted a digit on the first phone page at 488x1055. With the same launch options, the railway app accepted G2, Phigros reached its title and privacy prompt at 1055x488, and LangEasyLexis reached the privacy prompt with an empty body offline. No terms accepted or credentials submitted.

## 2026-12-30 23:57:46 UTC+08:00 · Refresh deferred UIKit content after interactive activation

A cold first composition of LangEasyLexis 5.11.14 took 3.38 s. The adaptive idle delay then left the privacy sheet blank for another 14.05 s before the next composition began. Schedule one refresh on the next eligible main-loop turn after a successful interactive activation frame. Keep normal idle throttling and scripted timing intact. No application-specific rendering rules or network policy changes are needed.

With client networking enabled on Windows x64 the interval between the first two submissions fell from 14.72 s to 1.87 s. Two fresh installs displayed the body without input, 1.36 s and 1.55 s after the dialog was detected. After consent in the isolated test profile and dismissal of the age sheet using its close control, the sign-in page displayed phone, Apple and alternate options. Branding overlapped the slogan. No age or credentials were submitted and authentication was not tested.

Added an opt-in offline WSAPPLE_LANGEASYLEXIS_IPA test using the shared installed-window harness. It checks the title and multiline content without tapping consent. The IPA suite passed 46 tests including Telegram first entry, with the optional Phigros installation skipped. The stricter contrast check passed separately. Legacy delegate window, display link and scroll paging tests passed.

## 2026-12-31 00:12:24 UTC+08:00 · Detect pass grouping for pipelined application Metal queues

The launcher already requests pipelined drawables, but intermediate passes still waited individually. Probe the bridge with an empty pass drain once at queue creation and enable ordered grouping on success. Respect both explicit batch overrides and leave the system GPU default, display clock and compressed texture profile unchanged. No bundle-specific selection. Added automatic and opt-out pixel checks. All 15 GPU tests passed with the local x64 bridge.

Phigros 4.2.0 build 5 on Intel Arc 130T with iOS 24C69, offline. The last 12 seconds of the adaptive title window went from 23.35 to 49.61 unique D3D12 paints/s and P95 from 57.64 to 24.84 ms. See docs/ios-frame-profile.md for the explicit control. In separate uncapped 1920x1200 drawable trials with compressed texture compatibility and a copied home, forced grouping before vs automatic after measured 51.08 vs 50.34 title, 16.22 vs 15.20 chapter, 37.19 vs 38.64 selection and 84.57 vs 83.00 chart. The latter 30 s of 光 HD 7 had 2492 direct D3D12 paints with no pixel readback and 14.61 ms P95. No note input. These single samples describe host throughput, not physical refresh or input latency. Chapter remains execution-bound.

## 2026-12-31 00:24:41 UTC+08:00 · Chain x64 translated iOS branches across identity pages and reduce TLB collisions

The x64 translator can chain direct A64 branches between identity-mapped instruction pages in the 16 KiB iOS runtime. Keep dyld links separate and rely on existing unmap and execute-revocation invalidation. Raise the TLB floor to 16384 entries at an existing flush only for a busy MMU mode. This costs more memory in those modes. Fold higher page digits into the host page-node cache to reduce correlated conflicts. Cover direct branch revocation, remapping and 64 MiB data aliases. Include the shared TLB regression in the x64 test build.

Compared two 6f51112 runs and two optimized runs on the same Phigros route. Pooled host paints/s changed from 50.59 to 56.60 at title, 15.96 to 17.85 in chapter, 39.18 to 44.20 in selection and 83.90 to 88.74 on 光 HD 7 without note input. Chapter median fills fell from 1286.5 to 804 but P99 interval rose from 116.08 to 117.21 ms. The separate memory-only chart trial reached 79.01 paints/s. See docs/ios-frame-profile.md and the linked counters for conditions.

Built x64 and passed seven Unicorn checks covering budgets, indirect and direct branches, TLB, store and load exits, comparisons and SVC arguments and results. Five firmware checks passed for UIKit activation, display links and pthread behavior.

## 2026-12-31 00:45:12 +08:00 — Phase 5A Safari resources

The D27AP 24C69 SystemOS overlay contains nested toolbar presets, scripts, page templates and localization tables that the fixed language list missed. Enumerate the nine Safari and WebKit framework trees from the matching IPSW, validate each path against its bundle and use the existing OS-first overlay extraction. Keep AutoFillUI on OS. This leaves signed app staging and volume reuse unchanged.

Verified 28 firmware tests and 8 iDroid tests. The rebuilt extractor enumerated 1,523 overlay files on the local IPSW. A second inventory check found all 1,526 paths including AutoFillUI in the isolated system root. This checks file coverage only. Interactive app behavior requires a separate launcher session.

## 2026-12-31 01:09:09 +08:00 — Launcher session diagnostics

The previous system session ended with only the tail of launchd warnings visible. Added opt-in stderr logging for system boots only, with a separate UTC file per session and a 256 MiB limit. The launcher keeps draining stderr after reaching the limit. Built the x64 WinUI launcher with no warnings and verified a restart on the existing volume produced live launchd events.

## 2026-12-31 01:17:01 +08:00 — First-boot stock applications on D27AP 24C69

Added 30 removable apps to the existing first-boot policy. Each entry binds the firmware executable SHA-256, identifier, CodeDirectory hash and explicit signed container requirement to the matching 24C69 static trust cache. Kept the existing parent, category, DER entitlement and container checks. Bundles without an explicit supported container policy remain excluded. Existing volumes keep their installation state.

Enumerated complete regular-file trees for 28 apps. Health and Reminders have Windows-incompatible wildcard credential names, so their root files, signatures, app intents and plug-ins use scoped extraction. Validated 4,408 listed files against the local root. The x64 launcher created 33 bundle containers on a fresh volume. The native codesign --staged-apps test passed for all 33, along with 29 firmware tests and 8 iDroid tests. These checks cover staging and launch authorization, not foreground rendering.

## 2026-12-31 01:26:34 +08:00 — Registered app verification

The native --registered-apps test stopped on an image open in a deep launcher profile with widget paths up to 277 characters. Read the verified app and widget paths through the same handle-relative mounted-image operations as the system worker. The same profile now passes all 33 registrations, including the required data container and widget checks.

SpringBoard wrote two pages and four dock entries. The first foreground attempt was interrupted by repeated backboardd render-pipeline failures. The packaged bridge dated December 28 predates the December 30 GPU changes. Rebuilt wsm_reims.dll and verified the installed copy matches the new release binary before restarting through WinUI.

## 2026-12-31 01:27:55 +08:00 — Refresh cached workspace graphics bridges

A branch switch left a December 28 DLL in the Cargo target directory even though the checkout includes newer attachment formats. When packaging a workspace bridge with both pinned source checkouts present, run the existing incremental vGPU build first. Preserve the external WSM_REIMS_DLL override and prebuilt-only deployments. Parsed the PowerShell script and ran the packaging branch with an isolated output path. Cargo finished in 0.24 seconds and the copied file matched the release SHA-256.

## 2026-12-31 01:40:09 +08:00 — Demand-paged anonymous arenas for WebContent

Safari opened its start page, bookmarks and text input. The separate WebContent process trapped at JavaScriptCore+0xbce000. The matching cache identifies the fatal Gigacage allocation failure. Its private anonymous RW mmap requests 32 GiB, trims both sides around a 16 GiB boundary and advises the surviving range as reusable.

On paging backends, represent large private anonymous RW allocations as cold address intervals between the heap and the commpage window. Allocate resident pages only on access or protection changes. Track replacement, region lookup and partial unmap alongside existing mappings, retaining private memory accounting and rejecting execute access. No JavaScriptCore environment overrides or binary patches.

Rebuilt the host. The --jetsam and full native memory suites passed, including alignment, both trims, first access, protection checks, upper bound, reuse hints and release. The launcher reboot restored the Mercury wallpaper and the Safari dock icon.

## 2026-12-31 01:45:47 +08:00 — Diagnose WebKit message failures

WebContent passed the previous Gigacage failure and checked in. On address-field activation MobileSafari trapped in the WebKit IPC sendMessage failure path. Added bounded Mach send failure metadata to the existing opt-in boot metrics, with no payloads, port names or addresses. Rebuilt and confirmed the launcher records failed sends with the originating guest PID and return code.

## 2026-12-31 01:56:42 +08:00 — Preserve distinct send failures

The launcher restored 34 SpringBoard entries including folders' contents. Camera is installed but absent from the layout. In Safari the on-screen keyboard entered data:,ok and the page began loading. The GPU extension exited with status 1 before navigation. MobileSafari later trapped at the WebKit sendMessage error path and the page never displayed its text.

Repeated queue timeouts exhausted the per-process diagnostic limit before the failure. Deduplicate by message ID, header flags and result and separately bound rejected descriptor diagnostics. The x64 host rebuilt with the existing four initializer warnings. No changes to Mach right acceptance.

## $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz') — Batch System Mode child process checks

On every system call and scheduler pass the supervisor inspected the whole child table for critical exits. An any-child wait also queried each process individually. Keep ordered, non-owning handle lists for all children and the subset with a crash policy. Probe in batches up to the Windows wait limit. Only a timeout proves a batch is still running. On a signal or a failed query, use the original ordered status checks, crash policy and wait4 writeback. Remove handles before releasing their owners. The idle wait still reserves the IPC event slot and uses the same overflow deadline. Guest clocks, service selection, graphics settings and process limits are unchanged.

Compared the 0.1.1 and updated Table methods in optimized local test builds. The fixture opened distinct Windows handles to the same live process, set a message event for idle waits and assigned every twelfth record a crash policy for the critical subset. Eight alternating pairs, with median elapsed microseconds per call below. This measures host supervision cost only. The single-child measurements were within about 3% for wait and idle.

| Operation | 96 before | 96 after | 191 before | 191 after |
| --- | ---: | ---: | ---: | ---: |
| Nonblocking wait for any child | 16.27 | 5.64 | 34.39 | 11.08 |
| Idle wait with a ready message | 14.30 | 7.42 | 15.82 | 7.33 |
| Critical subset check | 1.41 | 0.72 | 2.86 | 1.07 |

The native child-watch regression covers the Win32 limit, a zombie beyond the first batch, live critical handles, removal and order. A local Table fixture additionally exercised real child exits, group selection, failed writeback and retry, one-shot message wake, crash and nonzero exit handling. All 90 Phase5A tests passed. Rebuilt the x64 host and GPU bridge with the existing warnings. The registered-apps check passed for 33 apps. The launcher reopened the same 24C69 data volume at clock divisor 6 and displayed the SpringBoard wallpaper, icons and Dock. The two blank widgets persisted. Concurrent test builds and varying launch order preclude a reliable boot-time comparison.

Safari displayed its start page on first launch and the tab overview on relaunch. Both attempts ended in SIGTRAP. Both the 0.1.1 session and this build logged the same two final send failures for message 0xdba1dba (0x10000004 and 0x1000000c). WebContent also trapped in both sessions. Tab navigation could not be verified. No Mach IPC or WebKit behavior was changed.

Clock opened from the Home Screen and switched from World Clock to Alarms. Left the launcher session running on Alarms.

## 2026-12-31 03:16:20 +08:00 — Correct the System Mode volume fixture

The boot data test returned 81 on a clean build of 28bb256 and on the updated host. The volume projection already reports ATTR_CMN_FNDRINFO in validattr for both system mounts. The fixture still expected the earlier mask. Include that bit in the expected capabilities and keep all word, padding, length and nativeattr checks. Rebuilt the guest and confirmed test_boot_system_data passes on both hosts without changing volume behavior.

## 2026-12-31 03:20:26 +08:00 — Reduce direct launcher preparation time

Use one parsed launchd registry per direct launch for service policy and volume checks. Resolve program paths only for the labels needed by the override inventory, after grouping duplicate labels. Continue to generate the full TSV and retain the inspection JSON and binary plist for the collector. The direct launcher previously discarded those two files. No policy is reused across boots.

Compared separate Python process launches on the same 24C69 firmware with two isolated, marked data volumes in skip-setup mode. One warm-up and six alternating pairs while a System Mode session was running. Median preparation was 2.118 s before and 0.922 s after. This includes Python startup and volume preparation. The TSV and all 11 volume files matched byte for byte in each pair using the same Python hash seed within each pair to stabilize dictionary ordering. Different seeds can change XML key order. The collector and daily launcher test now compares the policy bytes as well as volume files. All 90 Phase5A tests passed.

## 2026-12-31 03:22:38 +08:00 — Reduce System Mode startup waits and panel latency

On the launcher path each worker used to enumerate the entire LaunchDaemons directory when looking up the hardware memory profile. Start that private VFS scan with a native filename filter. Keep the same record parser, exact guest name validation and ambiguity handling. A missing query API or unsuccessful initial batch falls back to regular enumeration. The expanded fixture spans multiple directory batches and includes case variants, invalid product names and unrelated files.

Reuse the scheduler's high-resolution timer for finite child waits when a spare Windows wait slot exists. The full-set fallback, message priority, process status checks and timer resolution outside the scheduler are unchanged. The panel now wakes its reader after a committed publish or withdrawal, and on accepted host contacts. Writers inherit signal-only access alongside the existing panel mapping. The reader still checks sequence and route ownership and retains the 8 ms fallback for timed gestures, unavailable notifications and subscription changes. The optional boot metrics log the first frame submitted to the desktop before presentation is confirmed.

Local measurements on the same 24C69 firmware and x64 host:

| Controlled operation | Previous median | New median |
| --- | ---: | ---: |
| Open, enumerate and close the profile directory | 242.65 µs | 73.95 µs |
| Child wait with a requested 3 ms deadline | 12.42 ms | 3.41 ms |
| Synthetic frame publication to reader pickup | 15.23 ms | 0.022 ms |

Four alternating process pairs produced 48 groups of 50 scans per build with identical match counts. Frame pickup used 240 small shared-panel samples per path with the producer sleeping 1 ms before publishing, which tends to synchronize with Windows timer ticks. It excludes composition, guest execution and screen refresh. A separate fixture alternated 40 waits per path, including cases with no message handle, and verified message wakes at 1 through 96 children. The slower relative subcache open experiment and the inconclusive alternate memory mapping were discarded.

The 19 boot tests, 90 Phase5A tests, pointer tests and native panel/registration checks passed, including 33 staged apps. The GPU build's two test groups passed (55 and 47). The first updated host submitted a frame at 158.288 s. Some icons were still loading after four minutes during concurrent tests. Clock opened and switched from World Clock to Alarms. Closing the window returned exit code zero and left no iuwp processes.

With the updated launcher preparation the interval from log creation to the first launchd clock sample was 1.97 s, compared with 3.14 s on 28bb256 and 3.18 s before the launcher change on the updated host. This uses the logged 24 MHz clock with divisor six and the host performance counter. Keep this interval separate from time to an interactive Home Screen.

A second boot using the same launcher profile without concurrent tests submitted its first frame at 159.527 s. Icon rendering remained slow. At 229 s after the launchd clock sample the icon service had consumed 119.48 CPU seconds and was still populating the first page. No whole-boot or guest FPS speedup is established.

## 2026-12-31 03:36:39 +08:00 — Verify the retained System Mode configuration

Repeated six alternating preparation pairs with the emulator closed while a host build ran. The median fell from 0.916 s to 0.578 s. The generated TSV and 11 volume files still matched within each pair.

Tested a larger translated code cache for iconservicesagent (128 MiB vs 32 MiB). At approximately 256 s after the first launchd clock sample the larger cache had populated eight first-page icons versus seven with the default, with 265 MiB vs 188 MiB of private memory. The first frame was submitted at 164.893 s vs 159.527 s. One extra icon in a single comparison was insufficient evidence to justify the memory cost. Discarded the experiment and verified the restored host binary against the saved tested build by SHA-256.

Launched System Mode again with the WinUI launcher and the same 24C69 profile. The first launchd clock sample came 1.98 s after log creation. The panel submitted its first frame after 159.961 s. The Home Screen appeared with icons still loading. Opened Clock during loading and switched from World Clock to Alarms. This checks the input path and application launch without establishing a frame rate or end-to-end input latency improvement.

## 2026-12-31 08:00:35 +08:00 — Count real System Mode window paints

Pass each published panel sequence into the existing desktop frame profiler when IUWP_BOOT_METRICS is enabled. A repaint keeps its original sequence, so the first successful paint of each sequence can be counted once. This does not capture pixels or enable tracing for normal boots. Built the x64 host and verified D3D12 paint records with the WinUI launcher. With 24C69 at 390×844@3, animations in Clock showed roughly 100 ms between new frames even though most paints took 4–8 ms. The running stopwatch settled around 200 ms. Both intervals are consistent with the launcher's sixfold guest time scaling. Measure subsequent trials by host elapsed time.

## 2026-12-31 08:17:29 +08:00 — Reuse retired System Mode GPU snapshots

A windowed boot was creating a shared D3D11 texture, duplicating its NT handle and importing it into D3D12 on every frame. Keep up to five stable slots in the broker, enough for the three swap-chain flights, a queued frame and a producer. The supervisor advertises unused slots with the next acquire. A pending ticket keeps its own reference. The current frame and queued GPU copies retain the supervisor lease through fence retirement. A busy or mismatched pool takes the original one-shot path. An unfenced consumer disables recycling. The ticket lifetime, capture path and three-ticket backlog remain unchanged. The pool can retain about 57 MiB of image storage at 1170×2532, including images already in flight.

Extended system_gpu with held-frame pixel checks across saturation, handle reuse and the consumer veto. Both system_gpu and system_gpu_panel passed on the Intel Arc 130T, including D3D12 presentation, CPU fallback and return to GPU. Rebuilt the x64 host. All 19 selected boot and 90 Phase5A tests passed. During the 30-second stopwatch sample at clock divisor three, median desktop paint time was 3.833 ms without recycling and 0.426 ms with recycling. This measures window work only. The two runs produced 300 and 289 new paints respectively. The lower paint cost alone did not raise stopwatch throughput.

## 2026-12-31 08:17:47 +08:00 — Increase interactive System Mode cadence in the WinUI launcher

Use the existing offline clock divisor three by default in the launcher. Six limited a 60 Hz guest animation to around ten updates per host second. The compatibility checkbox selects the previous divisor six before launch. This affects all guest time including timers, gesture timing and watchdog deadlines. A slower machine can need the previous setting to avoid launch timeouts. Keep a single clock for the entire process tree, the 192 process limit, the original service policy, GPU composition, 390×844@3 display and the same data volume. Standalone application mode and CLI defaults are unchanged.

Measured the first completed D3D12 paint for each panel sequence on the same host and 24C69 volume. The stopwatch window covers the 30 host seconds immediately before switching tabs. Then clicked Alarms and Stopwatch alternately six times with a 3.5 s pause after each click. The mixed interval includes static time, input handling and rendering. It lasted 22.28, 22.54 and 22.28 seconds respectively. Rates count new published frames, without checking individual pixels or physical monitor refresh.

| Configuration | Stopwatch paints / FPS | Tab sequence paints / FPS | Tab interval P95 | Longest tab interval | Median tab paint |
| --- | ---: | ---: | ---: | ---: | ---: |
| Original divisor 6 | 150 / 5.00 | 112 / 5.03 | 319 ms | 599 ms | 5.619 ms |
| Divisor 3 only | 300 / 10.00 | 91 / 4.04 | 486 ms | 832 ms | 4.492 ms |
| Divisor 3 with pooled scanout | 289 / 9.63 | 142 / 6.37 | 256 ms | 1216 ms | 0.489 ms |

These are single trials. Host memory pressure and background icon loading varied. The final run entered Clock after more icons had loaded. A long interval can include an idle page. The results do not establish minimum FPS or faster interaction in every app. The previous long session had ended in a launchd assertion before this work began. Long-duration stability remains unverified.

Opened Clock, started, stopped and reset the stopwatch, switched tabs and returned home via F8. A horizontal drag did not visibly switch stopwatch faces. No Safari navigation check in this pass. The launcher built in build/LauncherFps while another launcher was using the standard output. Ran the launcher UI test against this build with the isolated test profile. The first cleanup hit the busy guard while the empty library was already visible. Wait for settings to become enabled again. First run, logo persistence, compatibility toggle and library navigation then passed.

## 2026-12-31 08:46:43 +08:00 — Reduce System Mode stalls during display updates

During two long Clock frame intervals (494 and 664 ms), Clock consumed about 484 and 641 ms of CPU time respectively. Published sequences arrived in order throughout the sampled interaction windows. The pauses point to work before publication. The compositor also repeatedly polled port sets and periodically lost resident pages during steady animation.

- Retain stable port map node addresses in ordered port sets and check live queue state on each probe. Remove memberships before moving receive rights or extracting nodes. Skip the failed single-port tree search when a receive-cache miss names a set.
- Combine signaling and waiting on each side of the serialized Windows GPU mailbox with SignalObjectAndWait. Keep the existing timeout, failure handling and explicit shutdown acknowledgement.
- Treat successful scanout as activity for the current two-second working-set sample. This avoids trimming the compositor while it waits on GPU work. Quiet intervals still allow trimming. Windows can still reclaim memory. The tradeoff is more resident memory during interaction.

Rebuilt the x64 host and launched through the WinUI launcher on the existing 390 × 844 @3x profile, Intel Arc 130T D3D12, divisor 3. Counted completed host paints once per new panel sequence using QPC. Each Clock round alternated Alarms and Stopwatch six times with a running stopwatch and 3.5 seconds between taps. These windows include idle time. They measure host paint cadence, without measuring physical refresh or input latency.

| Clock rounds | Paints / seconds | FPS | Median interval | P95 | P99 | Maximum | Intervals over 250 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Before, two warm rounds | 309 / 44.305 | 6.97 | 128.8 ms | 292.0 ms | 384.5 ms | 664.4 ms | 28 / 307 (9.1%) |
| After, four warm rounds | 662 / 88.846 | 7.45 | 119.2 ms | 286.7 ms | 407.3 ms | 592.2 ms | 45 / 658 (6.8%) |
| After, all six rounds | 885 / 133.72 | 6.62 | 130.0 ms | 345.7 ms | 490.2 ms | 592.2 ms | 102 / 879 (11.6%) |

The first two post-launch rounds reached 5.01 and 4.93 FPS with background icon processing active. There was no matching early baseline. Warm rounds reached 7.03, 7.28, 7.84 and 7.66 FPS. Warm P99 worsened and occasional long stalls remain. Separate trials of preferred CPU sets were inconclusive, so no scheduling overrides were retained.

In separate 25-second steady stopwatch windows both builds painted 250 frames (10 FPS). P95 changed from 113.3 to 115.1 ms and maximum from 131.2 to 120.2 ms. Backboardd page faults (soft and hard combined) fell from 13,037 to 135. Its working set previously fell from 95.3 to 14.1 MiB and remained near 115 MiB in the new sample.

Passed trust_ports, native-memory, system_gpu, system_gpu_panel, 19 boot tests and 90 Phase5A tests. Added tests for multi-set move and destruction and the activity sample reset. Verified Clock tab changes and stopwatch start, stop and reset. Restored the inactive 12-minute timer selection and left the launcher session running. Safari and long-session stability were not retested.

## 2026-12-31 09:51:54 +08:00 — Phase 5A P0-1, signed widget launches and long paths

Extracted WidgetKit executable paths, bundle owners, signing identifiers and CodeDirectory hashes from the installed 24C69 app set. Added the 32 missing pins to the existing three. Untrusted volume metadata cannot authorize an executable. Each real image still has to match the firmware trust cache, launch constraint, plugin profile, credentials, parent and independent MCM records. Carry the file identity from the verified SETEXEC handle into dyld to avoid reopening deep paths and accidentally identifying a different file. Added registry, malformed-path and handle-to-inode checks. Verified 35 real widgets and 33 real apps with codesign --registered-apps. All 19 selected boot tests and 90 Phase 5A tests passed.

Compared 82ac04a and this change using separate offline copies of the same stopped launcher data volume. Rebound the live owner records to the new NTFS file IDs and creation times in the test copies. Kept the profile path length fixed after a short-path pilot did not reproduce the Notes failure. Used x64 Release, 24C69, direct iDroid preparation, identical policy TSV, idle exit, 192 slots, GPU, 390×844@3, clock divisor 3 and boot metrics. No other emulator during the timed intervals. Local evidence in .local/p0/a1.log and b1.log. Times below start at the host panel timer, end at the first desktop submission and exclude launcher preparation. Both produced completed D3D12 paints and closed normally.

| Before first submission | Base | P0-1 |
| --- | ---: | ---: |
| Submission time in seconds | 180.926 | 182.100 |
| Recorded spawns | 264 | 223 |
| xpcproxy + 4864 initialization failures | 50 | 5 |
| Loader metadata open failures | 7 | 0 |
| Distinct extension check-ins with a session UUID | 12 | 22 |

Maps, News, Calendar, Tips, Stocks, Weather and Notes all checked in. A check-in does not prove a rendered timeline. Five other proxy failures remain. Actual extension execution adds work. The first comparison was 1.174 s slower and does not establish a whole-boot speedup.

## 2026-12-31 09:55:32 +08:00 — Reduce indirect branch conflicts in the x64 ARM64 translator

Profiling of the Clock interaction had identified translated code and block dispatch as CPU costs. A direct-mapped jump cache can repeatedly evict both members of an alternating branch pair. Give each target a second position in the adjacent slot, probing its natural position first. A refill moves the previous occupant to the paired slot. Hits do not write to the cache. The table keeps the same size. The tradeoff is an extra probe on a primary miss and competition with the adjacent index.

The indirect helper, CPU loop and explicit translation request all use the same full-key check, including flags, trace state, cluster and invalidation bits. Single-block removal checks both positions by identity. The low-bit pairing stays inside the existing aligned page flush for 4 KiB and 16 KiB mappings. The full flush clears the entire array. The patch is part of the x64 Unicorn build signature and applies to both System and Application Mode. Guest clocks, scheduling policy, GPU behavior and the native ARM64 backend are unchanged.

Extended the indirect branch test to require 8,190 cache hits after two cold exits in both layouts. Request the two different block lengths through the explicit cache API before removal, execute permission changes and remapping.

Earlier candidate measurements used six alternating baseline and candidate invocations with seven samples each per layout. Median thread cycles per branch changed from 112.22 to 20.28 in the intentional collision case and from 18.42 to 18.65 without collisions under concurrent load. Full-table hits in the collision case fell from 8,190 to zero. These figures describe a synthetic loop. No Clock FPS improvement or 30 FPS result has been established. The isolated launch had not painted after 204 seconds under memory pressure when live observation stopped.

Before the final helper consolidation the x64 indirect, budget, launchd and SVC checks passed, along with 90 Phase5A tests, 30 boot tests with the IPC bridge, and 16 cache tests after relinking the standalone fixtures using the ld64.py recipe. Final review was static only. Applied the patch over the pinned patched Unicorn tree, checked all probe, refill and invalidation sites, ran Clang syntax checks on cpu-exec.c, tcg-runtime.c, translate-all.c and unicorn_indirect.c, parsed the PowerShell build script and ran git diff --check. The consolidated source has not been runtime-tested.

## 2026-12-31 10:13:49 +08:00 — Reduce A64 dispatch and scheduler overhead

An indirect branch missing both paired jump-cache slots entered the generic lookup and probed the same slots again. On x64 the validated A64 path now passes the original hash, flags and cluster-adjusted compilation mask to an out-of-line full-table refill. A missing translation still exits through the normal epilogue. Dynamic and single-step state still use the generic CPU lookup. Keep all address, state, trace and invalidation comparisons. Retain the existing combined comparison on ARM64 hosts.

Compared optimized x64 assembly with 5bf950a using the pinned sources and the same Clang target and O3 flags. Inlining the shared helper allows the normal entry to omit the optional diagnostic counters. Short-circuit key comparisons reduced saved nonvolatile registers from three to zero in the production lookup. The generated helper has no stack frame or ordinary calls and tail-transfers to the refill or dynamic path on misses. This trades additional conditional branches for lower register pressure. It establishes a code-generation change only.

In the translated scheduler a blocked thread can become ready before another guest thread runs. Defer its CPU snapshot until another thread or worker is actually selected. Retain the pre-poll synchronization stamp, pending result delivery, exclusive reservation handling on switches and the existing ready queue order. Reuse the timer scan on early rotations, recompute after polling work and skip counting thread slots when an idle worker can be reused.

Store pending wait4 argument banks only for blocked callers in ascending thread-slot order. This avoids scanning all 65 slots on every scheduler poll at the cost of allocating a map entry when blocking. Check the earliest finite receiver deadline once per wake probe and avoid clock reads for indefinite waits. Actual completion still checks message and semaphore state before timeouts.

Added regression cases for a full-table hit after three targets contend for a pair and for independent finite and indefinite Mach receives terminated in reverse order. Verified patch application on both host architectures, parsed the build script and checked the x64 C and C++ translation units with Clang syntax-only diagnostics. Existing initializer and Winsock include-order warnings remain. Reviewed optimized assembly and ran git diff --check. Static review only. No guest, launcher, test executable or UI was run for this change. Runtime behavior, frame cadence and latency remain unverified.

## 2026-12-31 10:16:03 +08:00 — Phase 5A P0-2, account for recent XPC demand during reclamation

Discarded a proportional exit-budget experiment. Its two submissions took 198.532 s and 224.273 s (c1 and c2). A local file search overlapped the first. Smaller batches did not reduce reloading and the original budgets are restored.

Instead the worker notes newly received synchronous XPC requests at a scheduler wait. A new request invalidates a pending idle grant without marking the daemon clean. In iDroid mode the manager skips recently used daemons for the existing policy interval while host memory permits. At less than 3% physical availability or at most 600 MiB physical or commit headroom the manager retains all originally eligible candidates. Suspended extensions, clean/dirty semantics, existing restart history and the guest clock remain unchanged. The timestamp resets on exec and slot reuse.

Added coverage for a grant racing a request, unchanged clean state, elapsed intervals, clock ordering and reset. Passed the native codesign suite including 35 installed widgets and 33 apps, 19 boot tests and 90 Phase 5A tests. Same isolated-volume procedure and policy bytes as P0-1. First submission fell from 182.100 s (b1) to 158.955 s (c3), 23.145 s faster in this pair. Both painted and exited normally. Spawns fell from 223 to 215 and idle exits from 41 to 39. Reloads before submission increased from 15 to 16. There is no demonstrated overall reduction in restart count or repeatable time gain from a single pair.

## 2026-12-31 10:26:25 +08:00 — Reuse Phase 5B resident pass grouping in System Mode

Based on the Stage 2 CPU work at 95f0af3. The shared vGPU client already records bounded groups of resident passes and submits them on a terminal draw, readback or resource barrier. Use its existing empty drain to probe support once per System Mode queue at the first eligible private pass. This preserves lazy connection on queue creation. Unsupported bridges stay synchronous. IUWP_BATCH_PASSES=0 disables grouping and the standalone drawable pipeline keeps its previous selection policy.

Track the last successful resident submission across encoder chunks. A successful terminal render submits preceding passes, so a normal grouped commit avoids the extra empty GPU request. Failed, empty and blit-only tails retain a drain if a group may be pending. Finish draws before releasing temporary stage uploads or multisample depth attachments because those releases would force submission anyway. Keep live IOSurface reads and writes out of deferred groups and reject continuation writes at the shared store before publication. Preserve the system broker fence waits, snapshot ownership and synchronous completion semantics. Each draw still travels through the existing GPU channel.

Extended system_gpu_panel with shared continuation rejection, private clears, explicit drain, readback and a shared terminal draw observed by a second client. Clang syntax checks passed for the arm64e system and arm64 standalone Metal and presentation sources with warnings as errors, and for the x64 system_gpu_panel, system_gpu, trust_ports and main translation units. Existing initializer and Winsock include-order warnings remain in trust_ports. Checked the patch with git diff --check. Static validation only. No launcher, guest, window or test executable was used. Actual frame cadence and runtime compatibility are unverified.

## 2026-12-31 10:41:23 +08:00 — Stage 3 GPU submission, synchronization and resource reuse

Share the standalone drawable pipeline's single outstanding submission, bounded completion tickets and private resource tracking with the system GPU client. The system guest probes queued drawing on first use. It can overlap CPU work with the last eligible private render. The worker owns a copy of the command bytes and releases it at completion even when a ticket is retained. A subsequent bridge access waits for that client. Status checks and ticket retirement stay local. Keep handler delivery, unretained commands, live IOSurface access, temporary resource cleanup and pending pass groups synchronous. Explicit submission waits confirm broker completion. IUWP_PIPELINED=0 disables private asynchronous draws independently of IUWP_BATCH_PASSES.

Use the broker's D3D11 copy timeline for presentation. Export a shared fence when available, duplicate its handle once per worker and enqueue the wait on the existing D3D12 flip queue. Order the D3D11 fallback copy against the same timeline. Captures, synchronous consumers and workers without a shared fence retain the blocking acquire. Consecutive snapshots use the ordered broker context. External accesses check the target's latest copy, or all views imported by that client when shader inputs may alias another surface. Skip the view scan when the timeline is complete. Keep the display lease until the consumer fence retires. Resize only available snapshot slots and give replacements a new generation to invalidate cached imports.

Combine deferred client creation with the first command and combine a new surface binding with its initial upload. Publish the key only after both operations succeed. Copy contiguous pixels in one operation and preserve the row path for padded images. Retire up to 32 validated private names locally and send them with the next broker call. A full batch forces a handoff. Shared views and releases that may flush a render group remain synchronous. The internal mailbox layout changed, so the host and GPU worker must come from the same build.

Extended system_gpu and system_gpu_panel coverage for failed first use, release batching and duplicate names, asynchronous status and failure, early release, client isolation, readback barriers, synchronous captures, queue waits and pool resizing with outstanding display leases. Both arm64e system and arm64 standalone guest sources passed Clang syntax checks with warnings as errors. The x64 system_gpu, system_gpu_panel, desktop, main and trust_ports translation units passed syntax checks with existing initializer and Winsock include-order warnings. Checked whitespace with git diff --check. Static verification only. No executable tests, launch, display interaction or FPS measurements were performed. Hardware fence interoperability, runtime behavior and the 30 FPS target remain unverified.

## 2026-12-31 11:00:17 +08:00 — Phase 5A P0-3, verified XPC peer queries and repeat timings

Worker traces linked the appleaccountd Swift fatal error to an unsupported LWCR v1 XPC peer predicate. Support a single $or and a flat $or-array of dictionary lookups followed by a canonical boolean true comparison. Resolve only the exact live audit token and use the verified DER entitlement slot. Preserve the original existence query. Reject unsupported branches, duplicate queried keys, malformed values and trailing data, even if a different branch matched. No service names or entitlement names select the result. The new native cases include both branch positions, mixed true and false grants, truncation, unsupported predicates and duplicate keys.

Dropped an experimental IODeviceTree expansion. The two builds with the extra nodes reached first submission in 240.707 s and 220.776 s but cryptexd still trapped 8 and 7 times. Those experiments are excluded from the retained builds below. The final change passed the native codesign suite with the 33 installed apps and 35 widgets, 19 selected boot tests and 90 Phase 5A tests.

Repeated the P0-1 method with fresh, equal-length clones of the same stopped profile and byte-identical service policy. Retained runs used the order a1, b1, c3, c4, b2, a2, e1, e2 with separate experimental builds in between. Each boot reached D3D12 paint and closed normally. Measurements cover the host panel timer to first frame submission, excluding launcher preparation. They do not measure time to first interaction. Each pair of counts is in run order and stops at first submission.

| Cumulative version | Local log IDs | First submission (s) | Mean (s) | Proxy init failures | Loader open failures | Distinct extension check-ins | Idle exits | Reloads | appleaccountd SIGTRAP | All SIGTRAP |
| --- | --- | --- | ---: | --- | --- | --- | --- | --- | --- | --- |
| 82ac04a | a1 / a2 | 180.926 / 147.946 | 164.436 | 50 / 59 | 7 / 8 | 12 / 10 | 34 / 10 | 15 / 2 | 3 / 3 | 26 / 21 |
| P0-1 db4354f | b1 / b2 | 182.100 / 179.238 | 180.669 | 5 / 6 | 0 / 0 | 22 / 21 | 41 / 39 | 15 / 15 | 3 / 3 | 24 / 25 |
| P0-2 1b0e572 | c3 / c4 | 158.955 / 239.005 | 198.980 | 8 / 10 | 0 / 0 | 20 / 29 | 39 / 16 | 16 / 0 | 3 / 3 | 21 / 31 |
| P0-3 | e1 / e2 | 246.218 / 205.797 | 226.008 | 11 / 10 | 0 / 0 | 28 / 29 | 44 / 44 | 12 / 18 | 0 / 0 | 30 / 24 |

The final mean increased by 61.572 s (37.4%) over baseline. These two samples per build show a regression in observed startup time. Memory pressure and the number of extensions running before first frame varied. The measurements do not isolate the cost of any one change. P0-1 reliably removed loader open failures. The P0-2 reload improvement did not persist through the final runs. In both P0-3 runs appleaccountd remained alive until ordinary idle reclamation. Other traps remain in cryptexd, duetexpertd, sharingd, homed, siriactionsd and sirittsd. No service was suppressed or marked successful to reduce the numbers. Keep this branch separate pending further performance work and interactive validation.

## 2026-12-31 11:02:24 +08:00 — System Mode shared read-only file mappings

The translated host now maps complete pages of read-only MAP_SHARED requests from read-only mounts directly through the Windows file cache. Selection depends on the mapping, descriptor and backend capabilities. A handle reopened from the validated file object blocks writers while any view survives. The guest offset may be unaligned to Windows allocation granularity. The padded final guest page uses the existing tail buffer and needs no live write notifications. If the view cannot be created, ordinary reads still validate EOF before a fixed replacement. Private, executable, writable and unsupported mappings retain their previous paths. Service policy, guest limits and JIT cache sizes are unchanged.

The full Windows native memory suite passed, including a new mapping probe for host backing type, offset, zero padding, protection, private mappings, failed fixed replacement, descriptor close, partial unmap and release of the write exclusion. All 39 ARM64 runtime tests passed against the optimized x64 host. Both builds retained the existing initializer warnings.

Compared 1b0e572 (A) with the updated host (B) on perf/system-readonly-mmap. Both used Zig -O2 x64, the same Unicorn library, IPC and GPU bridges, 24C69 sysroot, separate offline copies of one stopped launcher volume with 9,357 live owner records rebound per copy, identical service policy bytes, idle exit, 192 slots, network off, clock divisor 3, 390×844@3 and D3D12. No other iUWP host appeared in the samples. A native test build and run overlapped part of A. Windows process counters were sampled approximately once per second. Peak values cover the whole sampled run. Post-paint means use the first 20 samples following the first completed paint in each run, excluding shutdown. Panel submission times exclude launcher preparation.

| Metric | A | B |
| --- | ---: | ---: |
| First panel submission (s) | 186.451 | 200.132 |
| Sampled peak private commit (MiB) | 21,144.2 | 20,023.6 |
| Sampled peak private working set (MiB) | 8,135.3 | 7,501.6 |
| Post-paint mean live hosts | 121.4 | 140.8 |
| Post-paint mean private commit (MiB) | 20,975.0 | 19,789.0 |
| Post-paint mean private working set (MiB) | 7,872.2 | 7,254.6 |
| Post-paint mean private commit per host (MiB) | 172.78 | 140.55 |
| Post-paint mean private working set per host (MiB) | 64.85 | 51.52 |
| Logged idle exits | 35 | 0 |

A post-paint scan found 91 private read/write regions of 35,264 KiB in A. A scan of 140 hosts in B found zero such private regions and 103 read-only file views of icudt78l.dat at that size. The aggregate private commit reduction averaged 1.16 GiB after paint with 19.4 more live hosts. Both runs painted and exited normally. Both logged five UC_ERR_WRITE_UNMAPPED child errors. B submitted 13.681 s later. One pair with different service populations and background load cannot establish a repeatable timing effect or steady-state memory use. Local evidence is in the original workspace under .local/ro-ab (a.csv, b.csv, a.log, b.log, a-regions.txt, b-paint.txt and runtime.txt).

## 2026-12-31 11:37:18 UTC+08:00 · Integrate translated iOS optimizations with upstream main

Merged d43405e with 3bfe7e1. Kept both appended walkthrough histories in timestamp order. The paired jump cache, identity-page branch linking and TLB changes merged without source conflicts. Built the Windows x64 host and passed the shared TLB, budget, indirect branch, memory exit, comparison and two SVC checks.

## 2026-12-31 12:03:21 +08:00 — Phase 5A, draw the real WidgetKit scenes

On 24C69 with the stock launcher profile, both the Weather and Calendar cards remained black after application icons finished loading. Decoded the local system logs by image generation. WidgetRenderer_Default reported 2,225,595 texture creation errors (mostly 128×96) in the captured Persist segments. A diagnostic run with CPU desktop compositing still showed both black cards and 2,137,663 errors. The guest RenderBox path was the common failure.

Use the existing RenderBox software drawing option for the two verified renderer roles only. Match the system application profile, signing ID and CDHash and preserve explicit overrides. The renderer retains Metal access, other apps retain their defaults, and the desktop still uses GPU scanout. No replacement images, timelines or changes to the home layout.

Passed native codesign and installed app checks, including the new role, mismatched hash, override and idempotence tests. All 19 boot and 90 Phase 5A tests passed after isolating the per-boot trace directory from unit tests (reused guest PIDs conflicted with exclusive log creation on the first run). Three actual boots used fresh copies of the same profile and identical service policy. The patched run w3 submitted at 197.128 s and closed normally. No matching texture creation errors in the collected logs. Weather drew its location access prompt. Calendar drew its real placeholder but still lacked EKUICalendarsIntent and returned CHSErrorDomain 1103. Local screenshots are .local/p0/widget-before.jpeg, widget-cpu-control.jpeg and widget-drawing.jpeg. Calendar data requires a separate firmware resource fix.

## 2026-12-31 12:53:27 +08:00 — Phase 5A, restore the Calendar widget configuration

On 24C69 the staged Calendar widget declares an external Intents provider. The extracted CalendarWidget framework lacked its intent definitions. Restoring the firmware resources alone initialized the extension, but chronod still could not find the default configuration in the installed widget's LaunchServices record. The card remained a placeholder. Tests with just the installed resource or just an index rebuild failed separately. Registration with both present succeeded.

Include the Calendar framework resources and app intent metadata in firmware extraction. For new or reused skip-setup volumes, check the provider ID, extension roles, supported intents, container owner and installed widget manifest. Publish the original provider definition in the installed widget only when the Base.lproj directory is absent. Back up the derived per-user application index in the lsd container on this transition so LaunchServices can rediscover it. Preserve the system-only index and existing resources. Older extracted roots need the added files from the matching IPSW. Added the ten absent files to the local apps-24C69 extraction. Left the original launcher data volume untouched.

Passed 19 selected boot tests and 91 Phase 5A tests. Boot w9 used a fresh clone of the old profile with ordinary session preparation, the same service policy and a binary identical to iNT/build/iuwp.exe. D3D12 first submission took 310.826 s during migration, before the widgets and icons finished drawing. This single run includes application reindexing and is not a steady-state timing comparison.

The first CalendarUpNextWidget request without an intent still reported CHSErrorDomain 1103. LaunchServices indexed the installed definition, chronod resolved EKUICalendarsIntent and the configured timeline request succeeded. No matching texture creation errors were found in the captured Persist segments. The final desktop showed all home icons, Wednesday 30 with No Events Today matching Calendar, and the native Weather location permission prompt. Networking was off and no location permission was granted. Live forecasts and additional cards in stacks were not tested. Local window captures are .local/p0/widget-before.jpeg and .local/p0/widget-after.jpeg. After a normal exit (0), repeating session preparation preserved the SHA-256 hashes of the installed schema, both current indexes, the single backup and the service policy.

## 2026-12-31 13:07:05 +08:00 — Prepare the read-only mapping change for main

Applied the mapping and regression test from 1fd12ba to 3fceedb without the separate widget and idle-exit changes on its original parent branch. Preserved both walkthrough histories in chronological order. The A/B observations above are from the original branch pair. They do not measure the newer translation and GPU changes on main.

## 2026-12-31 13:19:53 +08:00 — Merge Phase 5A startup and widget fixes into main

Merged fix/phase5a-startup-p0 at f8c90d8 into 3fceedb. Retained the translator and GPU changes on main. Only the appended walkthrough histories conflicted. Kept both histories in chronological order and verified the stable patch IDs against each parent for all other files.

Rebuilt the x64 iNT host and passed the registered app and widget signing checks, 19 selected boot tests and 91 Phase 5A tests. The earlier widget screenshots and startup measurements belong to the fix branch. This merge did not repeat the graphical boot or benchmark. The slower P0 startup mean remains an open performance issue.

## 2026-12-31 13:21:59 +08:00 — Synchronize PR 2 with the startup and widget merge

Merged b2426ee after the startup branch landed independently. Preserved all walkthrough entries in timestamp order. The source merged cleanly. The prior PR build passed the local native memory suite, 39 ARM64 runtime tests and the installed application helper case. GitHub Actions run 52906205285 failed the helper case with exit 49, matching the earlier main run 52895203128.

## 2026-12-31 13:24:17 UTC+08:00 · Launcher updates and support

Created the launcher branch in a separate worktree from 3fceedb to preserve the ongoing main merge. Added an English and Simplified Chinese support menu. Resolve the build version from Git tags or an explicit build parameter and check the canonical teamCreating/WSUAP latest stable release asynchronously. Keep update notices separate from installation progress and leave downloads to the user.

Keep a bounded in-memory event history. Export it with the latest optional system session log after a privacy warning, completing the ZIP before replacing the destination. Open an editable GitHub issue with build and runtime details only.

Passed the Release build, first-run and logo persistence checks, offline release parsing, ZIP and issue tests, and live menu checks for a newer release and an ahead-of-release build. Verified export cancellation after the dialog closed. Did not submit an issue, exercise the native save picker end to end or run a firmware session.

## 2026-12-31 13:31:33 UTC+08:00 · In-app launcher updates

Added confirmation, progress and cancellation for GitHub stable updates. Validate the asset digest, size, archive boundaries, required files and launcher assembly version before handing off to a bundled PowerShell helper. Wait for the old process, back up replaced files, restart and roll back on replacement or early startup failure. Restrict source trees to launcher files. Added a launcher-only ZIP to tag builds because the existing CI runtime archive omits WinUI.

Built with zero warnings and errors. Verified the live update offer and cancel dialog with a lower test version, ran the support and WinUI smoke checks, and exercised the local tag packaging commands. Isolated update tests rejected a damaged package, relaunched after launcher-only and full updates, preserved unrelated files, and recovered after a locked file. Fixed the lock handle overload during testing. No new GitHub release was published. End-to-end installation from a newer public release and remote CI remain unverified.

## 2026-12-31 13:34:16 UTC+08:00 · Merge launcher into main for v0.1.2

Merged launcher fac9038 into the latest origin/main 9366165. Both branches appended walkthrough entries, retained here in chronological order. All code merged without conflict. The offline support checks and whitespace validation passed. Selected v0.1.2 because the local 0.1.1 tag identifies an earlier revision. Package the merged WinUI build and refreshed Windows x64 runtime with the verified redistributable dependencies from v0.1.0.

## 2026-12-31 15:36:38 UTC+08:00 · Order shared GPU frames and size automatic landscape panels

Metal scheduling can precede the Vulkan batch submission. A separate fence signal could then reach D3D12 before the texture contained the new frame. Publish the signal at the asynchronous worker's existing successful completion point for direct and copy paths. This trades some overlap for correct ordering without introducing CPU pixel readback. The panel test now checks pixels after the producer fence and before worker retirement.

For automatic landscape sessions with the GPU runtime, derive panel pixels from the available desktop area at the original aspect ratio, bounded to 1x–3x. Keep the initial window DPI sizing, explicit displays and portrait startup unchanged. Higher resolution can increase GPU load.

Reproduced stale title frames over the Phigros 4.2.0 build 5 privacy dialog with v0.1.2. The fence-only run at 844×390 and the combined run at 1902×879 showed no such reversions in sampled windows. Tested windowed and maximized with isolated app data and launcher-equivalent arguments. A separate saved profile reached chapters, song selection and gameplay. All 480 frames in an eight-second chart sample used D3D12. This was a short sample, not a full-song benchmark. The installed package was untouched.

Passed the shared panel and desktop input checks, 24 catalog tests and 15 GPU tests. The initial offscreen timeout cleared after rebuilding the stale metalpass guest from current sources.

## 2026-12-31 15:38:29 UTC+08:00 · Launcher task progress and startup update dialog

Added localized stage labels, elapsed time, measured current-step percentages and counts. The firmware and IPA tools emit progress only on request. Keep IPA identifiers on stdout and exclude progress from failure messages. Report bytes for download and hashing, batches for extraction, files for IPA installation, and an activity bar with a running count during service discovery. Allow concurrent read-only access to an already downloaded IPSW. Show the stable release prompt on every startup with a newer version, deferring until profile initialization and any active operation finish. Dismissing it keeps the in-window update action.

Built with zero warnings or errors. Verified the startup dialog on three launches of a lower-version build and checked the normal current-version flow. Passed support and restart/rollback tests, 29 firmware service tests, TapLamp installation, update and archive checks, and a UI install of a 3,002-file test IPA. Verified cached 24C69 IPSW hashing in the window. After an Apple metadata connection closed early during the first scripted install, the isolated WinUI retry reached 24,129 service/resource extractions and passed system validation in about 8 minutes 17 seconds. Used the existing local IPSW and did not repeat the full network download or boot iOS.

## 2026-12-31 15:42:04 UTC+08:00 · F7 performance overlay for the iOS desktop host

Added a click-through, nonactivating owned window above the game. F7 toggles it without key-repeat flicker. Count successful paints of newly accepted frames once, excluding ordinary window repaints. Sample the composition adapter's process-local DXGI memory usage once per second while enabled. Show unavailable readings as dashes alongside the presentation backend and frame size. The overlay requires no guest texture readback or extra packaged tools.

Built the x64 host and exercised Phigros on an isolated desktop. Verified default-off, key repeat, live readings (303–319 MiB, D3D12, 1902×879), repositioning on maximize and dismissal. Desktop input tests passed including hit testing, missing memory stats and counter reset. The downloaded release was unchanged.

## 2026-12-31 15:47:47 UTC+08:00 · Build WSUAP v0.1.3 for Windows x64

Built the 0.1.3 WinUI launcher and x64 host from 8672fd0. Packaged the updated Vulkan bridge and current runtime scripts with unchanged dependencies from the SHA-256 verified v0.1.2 archive. Produced a full portable ZIP and a launcher-only update in build/release-013. The GPU fixes and F7 overlay require the full package.

Verified archive integrity and 536 extracted files, ARM64 hello (exit 42), first run, logo persistence, update recovery and restart checks. The extracted package ran Phigros offline with D3D12 at 1902×879 and live F7 readings before and after maximize. No release tag was pushed and no installed copy was replaced.

Full SHA-256 e18f223c970ef769953ff43680329ba6254561e2ab56ff13b318e1396ccb32af
Launcher SHA-256 57385612e6009b286ce2f97eba38d2b3dc36fbf00806faecaa324f0fd8106988

## 2026-12-31 15:55:40 UTC+08:00 · WSUAP v0.1.3 MSIX distribution

Built an x64 full-trust MSIX with package identity teamCreating.WSUAP and a dedicated non-exportable self-signed signing key. The packaged launcher uses bundled PowerShell and redirects updates to the release page to protect the Windows-managed installation. Documented packaging and included the manifest template. Retained the tested portable archive as an alternative without a certificate installation.

Verified WinUI first run and logo persistence for unpackaged builds, temporarily registered the developer layout and opened it through its application identity, confirmed local CoreCLR loading, then unregistered it. The bundled shell ran the ARM64 hello probe. Checked the CMS signature against the exported public certificate and compared 1,420 extracted payload files. Phigros showed the F7 HUD with D3D12 at 1902×879 from the extracted payload. No system trust change was made. Windows reports the expected untrusted chain until users trust the publisher. A trusted double-click install on a clean PC remains unverified.

MSIX SHA-256 2353698c4f178969a6c47a5ec95c28f97f6e1c9048c6671e3f244041351d5695
Public certificate SHA-256 0b058bf750a28989a81f538f4d96d3ffa706c9ab6fe27e215e01d822bb247499

## 2026-12-31 19:57:11 +08:00 — Keep borrowed Mach message bodies valid for Safari retries

Four previous MobileSafari launches recorded the same pair of errors for a 44-byte WebKit message with one descriptor. A full destination queue timed out, then the retry failed with invalid memory. WebKit releases the encoder buffer after a timeout and expects the kernel to return an owned virtual copy. The session transport retained the snapshot only until it returned the timeout.

Use the existing receive-side mapping logic to return the borrowed virtual-copy payload to the sender on both immediate and parked send timeouts. Track the original descriptor location independently of expanded transport descriptors. Leave an already owned mapping intact until enqueue and check that the sender has not replaced the descriptor before writing back. Keep the transport and right validation rules unchanged. See [WebKit MachMessage::send](https://github.com/WebKit/WebKit/blob/main/Source/WebKit/Platform/IPC/cocoa/MachMessage.cpp) and [XNU pseudo-copyout](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/ipc/ipc_kmsg.c).

The new full-queue test failed against 94d840c at the unchanged descriptor. With the fix it passed two timeouts, erasure of the source, successful retry with the original bytes and release of the mapping. Also tested parked expiry and replacement of the descriptor by another thread. The native trust_ports suite and --service-bootstrap, 19 selected boot tests on the rebuilt x64 host and 91 Phase 5A tests passed. Closed the separate 192-process diagnostic boot before the desktop appeared due to low host commit headroom. Interactive Safari verification is separate.

## 2026-12-31 20:38:29 +08:00 — Support masked WebCore stream buffer handles

In the 192-process sf3 boot, a cold Safari launch hit the scene-create watchdog. Relaunch reached the start page, tab switching, address editing and submission of data:,ok. WebKit's 44-byte send timed out without the former invalid-memory retry. The GPU service logged a voluntary low-memory exit while idle. WebContent then trapped in WebKit+0x9cefc when StreamClientConnectionBuffer could not get a SharedMemory handle. The matching 24C69 caller requests a data-address share with the protection mask bit, which makeEntry did not recognize.

Decode the layout independently of VM_PROT_IS_MASK and retain the mask in capturePages. Keep the existing source protection checks and writable alignment rule. The ARM64 guest test exercises masked read and write shares between processes, write denial on a reader and rejection of a displaced writable base. The revised test failed on the prior host. Four bootstrap and registered-right tests, 19 selected boot tests and 91 Phase 5A tests passed on the rebuilt x64 host.

Using the same sf2 test volume, offline policy and clock divisor of three, sf4 reached first panel submission at 406.543 s. Two early launches ended in SIGKILL. One launch rejected a different 56-byte kernel object transfer and trapped. Another opened the start page and accepted data:,ok from the onscreen keyboard. The page had not painted its text yet. Sampled the active WebContent thread in protectPages, faultAnonymous and uc_mem_map during this wait.

## 2026-12-31 20:56:33 +08:00 — Batch cold anonymous mappings during WebContent startup

In sf4 the WebContent worker had used 477 seconds of CPU with a blank page. Repeated samples showed protectPages walking the sparse arena one page at a time through faultAnonymous and uc_mem_map. Each map rebuilt the emulator address space. Map each contiguous cold span once, stopping at resident pages and the requested end. Retain per-page region metadata and the normal memory budget. Ordinary faults still commit a single page.

The native mapping and jetsam tests passed, including a marker between 64 and 32 cold pages, the read-only protection and the untouched next page. The ARM64 probe reserved 32 GiB, wrote a marker, protected 32 MiB, checked the marker and a zero, restored write access and unmapped. Elapsed host process times in order were 5685.6 ms before, 52.0 and 52.7 ms after, and 5292.0 ms before. These include fixture boot and are not Safari navigation timings. Four rights tests, 19 boot tests and 91 Phase 5A tests passed.

With networking off on the same test volume the sf5 host submitted its first panel in 136.169 s. Two launches displayed the Safari start UI. All three launches, including one without touching the address field, hit the separate 56-byte MOVE_SEND failure seen in sf4 and exited at JavaScriptCore+0xaec67c. The former invalid-memory retry did not recur. Page rendering remains unverified.

## 2026-12-31 21:07:28 +08:00 — Identify the Safari launch failure as a Mach semaphore transfer

Classify unsupported kernel rights in the existing bounded diagnostics using local object membership. No raw names, addresses or message contents are logged. Transfer acceptance and lifetime rules are unchanged. The rebuilt x64 host passed 19 boot tests, 91 Phase 5A tests and four cross-process bootstrap and registered-right cases.

The sf6 boot on the isolated volume reached first panel submission at 195.116 s. The first Safari launch ended with SIGKILL at about 21 guest seconds. On relaunch the WebKit network process started and MobileSafari logged reason=semaphore for the first descriptor of a 56-byte message with MOVE_SEND. It exited at JavaScriptCore+0xaec67c without user interaction. Normal window close returned zero. The local semaphore counter and waiter list cannot represent a transfer between processes. The WSM bridge needs a live object, with shared permits and waiters and correct right lifetimes. An independent copy would lose wakeups.

## 2026-12-31 19:58:51 UTC+08:00 · Optional NPU inference for standalone iOS applications

Added a Windows x64 OpenVINO plug-in built with -Npu. A host-selected --npu-model grants one standalone process access to a compiled model through the private org.iuwp.npu Mach service. The guest can query byte counts and submit float32 buffers. The host checks lengths and memory access, copies input before writing output and reuses the inference request. This keeps file selection on Windows and avoids loading OpenVINO during ordinary launches. The plug-in explicitly targets the NPU and reports its execution device. Current scope is one static input and one static output, up to 64 MiB each. Existing Core ML and ANE calls are unchanged.

Added the guest C client, IPA launch options, a hardware regression and [usage instructions](iNT/docs/NPU.md). On a Core Ultra 5 225H with Intel AI Boost driver 32.0.100.5540 and OpenVINO 2026.5.1, the compiled device was NPU.0. Verified matrix multiplication and ReLU with two inputs, including overlapping buffers, in a freestanding ARM64 program and a temporary IPA using the original iOS libSystem. Also verified ONNX with a Unicode path, IR, unavailable service, malformed and multi-output models, bad addresses and byte counts. A clean directory without the plug-in ran hello with exit 42 and rejected an explicit NPU request with exit 125.

Quick passed. The shared IPC and bridge suites passed 55 and 47 tests respectively. A running session held the bridge DLL open during the copy step. Its SHA-256 matched the newly built file, so the iNT regression ran separately with the existing bridge and the active session was left running.

The x64 iNT build and regression completed successfully. The offline run skipped eight network tests requiring a sysroot, four optional third-party IPA cases and the Win32 clipboard check because CreateWindowStationW returned error 183. The NPU test was also run separately with a prepared application sysroot and passed both routes.

## 2026-12-31 21:05:49 UTC+08:00 · Automatic Core ML acceleration on the Windows NPU

Added an optional guest Core ML bridge to the x64 `-Npu` build. The standalone IPA launcher discovers linked Core ML frameworks and converts supported bundled ML programs into temporary OpenVINO IR outside the guest mounts. It reads bounded MIL statements and weights, validates the feature schema when present and leaves unsupported graphs to the guest. The application keeps its original executable and models.

Standard MLModel URL factories select the bridge for all-devices and CPU plus Neural Engine policies. CPU-only and CPU/GPU policies stay with Core ML. Each staged model has a separate Mach slot. The host compiles on first use and keeps each request for the launch. Slot zero still serves the explicit client. The guest supports contiguous Float16 and Float32 multi-arrays, synchronous and asynchronous prediction, and batches. Unsupported requests and NPU failures defer to the original framework. The host option `IUWP_COREML_NPU=0` disables automatic staging.

Verified the normal open and run paths with a temporary ARM64 IPA linked only against Apple system frameworks. On Intel Core Ultra 5 225H, OpenVINO reported Intel AI Boost on NPU.0. Two models compiled once each for five correct predictions, including a batch and async load and prediction. CPU-only, CPU/GPU and disabled launches avoided NPU execution. The four converter tests and the existing explicit NPU tests passed, including the installed libSystem client.

Tested the same executable with four unmodified compiled model bundles from the local macOS firmware inside temporary IPAs using an iOS application sysroot. Compared one deterministic input per model to the same converted graph on OpenVINO CPU. These measurements check device and tensor transport, without establishing Apple hardware parity or a speedup.

| Compiled model | Output elements | Maximum absolute difference |
| --- | ---: | ---: |
| wavernn_linear_model | 1152 | 0.007423401 |
| GNSSRangeErrorModel | 12 | 0.04032898 |
| sceneLuxB2DItpMLModel | 3 | 0.0003543496 |
| btcs_range_estimatorKparam2_0 | 1 | 0.0033168793 |

See [NPU inference](iNT/docs/NPU.md) for supported operations and repeatable tests. The automatic path handles a static single-input and single-output MIL subset. Private ANE clients, system boot and WSM remain outside this implementation. No third-party application binary or device-specific ANE driver was used as an end-to-end compatibility test.

Quick and the x64 NPU build with bridge and regression checks completed successfully. The shared IPC and bridge suites passed 55 and 47 tests. The offline suite skipped eight network tests needing a sysroot, four third-party IPA cases requiring external inputs and the Win32 clipboard check because CreateWindowStationW failed with error 183. The Core ML and explicit NPU firmware tests ran separately against the local application sysroot.

## 2026-12-31 21:33:57 UTC+08:00 · Launcher device capabilities

Added a collapsible, localized hardware summary and an on-demand rescan. Report the Windows CPU and configured launch modes. Check the bundled Vulkan bridge with a one-pixel clear/readback and query NPU availability through the installed OpenVINO runtime after checking the application Core ML components. Present PnP names separately from usability when optional components are missing or disabled. Run each driver probe in an isolated Python process with a 12-second timeout and cancel on window close. Keep model inference out of startup.

The x64 Release build passed with zero warnings. On this machine the Vulkan test returned Intel Arc 130T, OpenVINO identified Intel AI Boost, and the separate iNT NPU client verified inference on NPU.0. Tested the missing-component and disabled cases, custom GPU override, startup and rescan. A logo flyout timed out on the first combined UI run. The full rerun passed logo persistence, device detection, rescan, TapLamp install/update and library checks. No universal model compatibility or system-mode NPU execution is inferred from these probes.

## 2026-12-31 21:47:16 UTC+08:00 · System Mode Core ML routing for text detection

Added per-session model preparation to the x64 System Mode launcher. The host selects a signed ARM64 or ARM64e bridge after checking the platform identity and Core ML or Vision dependencies of a managed launchd child. Re-evaluate eligibility on exec so an xpcproxy replacement receives its own selection. Resolve only the task-local NPU name locally and leave the system bootstrap namespace intact. Guest applications keep their original binaries and framework APIs.

Added optional Vision resource recovery for matching firmware and included these resources in full 24C69 preparation. Converted static BGRA image programs with unsigned block weights, pooling, reductions, clipping, concatenation and bilinear upsampling. Pack all detector maps for one host inference and rebuild named arrays in the guest. The 24C69 Espresso detector omits portable weights. A unique local companion MIL program must match its framework, model identifier, training description, conversion metadata, input and output contracts. The matched 26C62 variant widens seven Float16 maps to the iOS Float32 interface. The companion source is configurable and can be disabled independently. See [NPU support](iNT/docs/NPU.md).

Built the Windows host, OpenVINO plug-in and both guest bridges with the NPU build option. Checked Python compilation, PowerShell syntax and whitespace. After verifying the matching IPSW version and launchd database, filled 418 missing Vision files in the local apps-24C69 system root, bringing the inventory to 431. Offline staging from that root produced the text detector IR and both runtime catalogs. Firmware, weights and generated artifacts remain local.

Added regression cases for model pairing, output order, schema mismatch and unsigned dequantization. Deferred all test runs, guest startup and hardware inference. Actual service selection, detector execution, precision and speed remain unverified. The bridge covers eligible MLModel predictions only. Direct private ANE requests, Apple HWX programs and the dynamic text recognition stage remain outside this implementation.

## 2026-12-31 22:13:49 +08:00 — CPU 6, share one x64 software TLB check across A64 load pairs

Added an opt-in `-PairedLoads` patch to the Windows x64 Unicorn build. Ordinary little-endian 64-bit GPR LDP and LDNP with distinct nonzero destinations can use the pair operation in the locally stopped, cache-configured iOS runner. The generated code selects the TLB entry with the starting address and compares the page of the final byte against its read tag. A hit performs two ordered 8-byte loads. A miss uses the original helper twice with the original access widths and guest restore PC. Both calls test for a local exit before publishing either register. Writeback remains in the A64 front end. Vector, signed, zero-register, hooked and cache-free cases retain the regular path. Stores are unchanged. An earlier alignment-only check made +8 loads take about 156 thread cycles per pair. It was replaced with the full 16-byte page-span check before the formal comparison.

On 94d840c, build A using `./iNT/tools/build-unicorn.ps1 -Output ./build/a/unicorn.a` and B using `./iNT/tools/build-unicorn.ps1 -PairedLoads -Output ./build/b/unicorn.a`. Run `./iNT/tests/unicorn_pair_load.ps1 -Baseline ./build/a/unicorn.a -Candidate ./build/b/unicorn.a` from PowerShell 7. The measured x64 archives had SHA-256 prefixes 522CD3005F6D933C and 988FA0A24840A270. Each process checks the sums of both destinations after eight pairs per loop for 100,000 loops. After a warmup, take the median of five batches, then the median across 12 alternating AB/BA pairs. Thread cycles include the accumulator and loop instructions. The raw samples are in [the comparison CSV](docs/ios-unicorn-pair-load-94d840c.csv).

| Case | A cycles/pair | B cycles/pair | Median within-pair decrease | B wins |
|---|---:|---:|---:|---:|
| LDP | 5.520 | 3.671 | 30.05% | 12/12 |
| LDNP | 5.525 | 3.766 | 29.99% | 12/12 |
| LDP at offset 8 | 5.287 | 3.687 | 31.40% | 12/12 |

Both archives passed 4 and 16 KiB page checks with a virtual TLB, disjoint code and data, regular and unaligned pairs, a missing or read-protected second page, register and PC preservation on failure, recovery after restoring permissions, base aliasing, ordered hooks and an MMIO stop during the first read. The candidate also passed unicorn_budget, unicorn_shared_tlb, unicorn_store_exit and unicorn_indirect. No whole-application timing was taken.

The normal permission tests follow `Engine::protect` in `engines/ios/unicorn.cpp`, which flushes the TLB with a shared cache. Run `./iNT/build/cpu6/A.exe --unflushed` and `./iNT/build/cpu6/B.exe --unflushed` separately for the physical-mapping negative control without a cache. Both returned 3 on this machine. After warming a pair across a page boundary and changing the second page from all access to write-only, both could still read the previous second word on both page sizes until a TLB flush. Both then reported UC_ERR_READ_PROT. This existing issue in the cache-free path needs a separate permission-invalidation fix. The pair optimization is disabled on that path.

## 2026-12-31 22:25:31 +08:00 CPU6 paired GPR stores on Windows x64

Added the optional `-PairedStores` experiment on top of `-PairedLoads`. The default build remains unchanged. For independent, nonzero 64-bit little-endian GPR sources with no writeback overlap, the local cached iOS runner can check one full write tag for the 16-byte span and issue two ordered 8-byte stores on an ordinary RAM hit. This is not an atomic 16-byte write. The existing A64 front end performs writeback after both stores. Hooks, other register classes, special operands, nonlocal runners and missing cache configuration retain scalar stores.

A miss, a dirty tracking flag or a page crossing uses the original single-store helper twice with the same restore PC. Each call checks for exit before proceeding. An initial implementation saved the high source before calling the first helper, which failed when a first-word MMIO callback replaced that register. The final helper receives the guest register number and reads its value after the first write. Both A and B passed the new callback regression on 4 and 16 KiB pages. They also passed partial writes on missing or protected second pages, first-page protection, permission restoration with explicit TLB flushes, unaligned pairs, hook ordering, MMIO stop after the first word, executable-page rewriting with no manual TB invalidation, copy and stack checks. B passed unicorn_pair_load, unicorn_budget, unicorn_shared_tlb, unicorn_store_exit and unicorn_indirect. No host protection changes were made.

Reproduce with PowerShell 7 from the repository root. A is the load-only 5c0f721 baseline, B adds paired stores. Archive SHA-256 values were `988FA0A24840A270ADEB8A20B8C6302857051CF415466E7CF583EA29AED8BF56` and `F9784E5BC511CA2E0DBA51122B83F0489CBCE41C95F48FE99F36205EFD3E7791`.

```powershell
./iNT/tools/build-unicorn.ps1 -Architecture x64 -PairedLoads -Output ./build/a/unicorn.a
./iNT/tools/build-unicorn.ps1 -Architecture x64 -PairedStores -Output ./build/b/unicorn.a
./iNT/tests/unicorn_pair_load.ps1 -Stores -Baseline ./build/a/unicorn.a -Candidate ./build/b/unicorn.a
```

[Raw store measurements](docs/ios-unicorn-pair-store-5c0f721.csv) contain 12 alternating AB/BA runs under the shared timing mutex. Each process warms up once per case and measures five batches of 100,000 loops with eight operations per loop. Values are medians of the per-process medians in thread cycles per operation. Decreases use the median of 100 × (1 − B/A) over the paired runs. Copy counts one LDP plus one STP per 16 bytes, cycling over a 128-byte working set. Stack counts one pre-indexed STP plus one post-indexed LDP on the same stack slot. These are hot-loop results only.

| Operation | A cycles | B cycles | Median within-pair decrease | B wins |
|---|---:|---:|---:|---:|
| STP | 3.399 | 2.018 | 40.05% | 12/12 |
| STNP | 3.209 | 1.957 | 40.05% | 12/12 |
| Copy | 5.185 | 4.078 | 24.03% | 12/12 |
| Stack | 6.236 | 7.060 | −7.39% | 0/12 |

The stack case regressed in every pair. Keep this version experimental and evaluate retaining the scalar path for stores with SP writeback.

## 2026-12-31 22:25:41 +08:00 | Phase 5A Perf 4

Reserved the guest range and full guest budget up front for eligible private zero-filled read/write mmap and Mach allocations of at least 256 KiB. The translated backend with a virtual TLB maps up to four neighbouring guest pages on CPU access, syscall copies or memory-entry capture. Boundaries, holes, protections and existing backing limit each run. Zero advice skips untouched pages. Fixed, shared, permanent, purgeable and initialized mappings retain their prior handling.

Compared this branch with 94d840c in separate x64 release builds on Windows. Each 24C69 run used a fresh copy of the same stopped data volume with 9,357 live owner records rebound, 192 slots, idle exit, clock divisor 3, network off and a 390x844@3 GPU window. Used the first launchd clock and the 64th metric-spawn timestamp, converted from guest ticks. Took the first host sample at or beyond that launch and closed the window about three seconds later. Both runs exited cleanly. This single pair measures early startup only. All 39 ARM64 runtime tests passed on both builds.

A then B reached the marker in 24.344 and 21.639 seconds. Both samples had 64 spawns and 47 live hosts. Aggregate private commit was 4,440.66 and 3,973.24 MiB respectively. This is a 467.42 MiB reduction in this pair. Scheduling and page-touch differences can influence the result.

Built tests/system/anonymous_commit.c like arenas.c with the Darwin linker and libSystem.tbd. Ran tests/anonymous_commit.py with baseline, candidate, sysroot and guest arguments in ABBA order. A 32 MiB mmap and 32 MiB Mach allocation together raised private commit by 64.91 MiB versus 0.78 MiB at reservation, about 65 versus 1.63 to 1.70 MiB at 1% touched, and 65 versus 17.26 to 17.38 MiB at 25%. Fully touched memory cost 66.18 MiB versus about 65 MiB eager. After unmapping, about 2 MiB remained above the initial sample versus 1.12 to 1.74 MiB eager. The guest verified zero fill, protection changes, written bytes, partial unmapping and fixed replacement. Dense workloads pay extra mapping overhead.

## 2026-12-31 22:28:52 +08:00 CPU6 keep scalar stores for SP writeback

The first store trial (727de74) regressed in every stack pair. Retain the original scalar translation for STP with a pre- or post-indexed SP and preserve the load selection from 5c0f721. A store using SP as an ordinary base without writeback remains eligible. No changes to the MMIO helper or host memory protections were required.

Added pre-indexed, post-indexed and offset SP tests. Each starts on a missing page, checks that SP and PC were preserved, maps the page, retries, and checks both words, SP and PC. They passed on 4 and 16 KiB pages for the load-only baseline and both store builds. The candidate also passed the original store checks, including MMIO register replacement and executable page invalidation, and the load, budget, shared TLB, store exit and indirect branch regressions.

Rebuild A with `-PairedLoads` and B with `-PairedStores` and repeat the PowerShell recipe above. The same 5c0f721 A archive and the new B archive (`738FD3DBE5B0D29A0F489E35549285C9CAC3E71D8C110CE78617D1D5E46F0D6B`) ran 12 alternating pairs under the shared timing mutex. [Raw measurements](docs/ios-unicorn-pair-store-sp-5c0f721.csv) use the same five-batch median and operation definitions as the first trial.

| Operation | A cycles | B cycles | Median within-pair decrease | B wins |
|---|---:|---:|---:|---:|
| STP | 4.026 | 2.341 | 39.95% | 12/12 |
| STNP | 3.955 | 2.473 | 39.44% | 12/12 |
| Copy | 6.188 | 4.820 | 24.97% | 12/12 |
| Stack | 7.367 | 7.409 | −2.03% | 5/12 |

The stack case now exercises the same scalar STP and paired LDP paths on both sides. The stack control still measured a 2.03% median paired slowdown with five wins in 12 runs. Its cause remains undetermined. The benchmark does not establish a whole-application improvement.

## 2026-12-31 22:53:53 +08:00 — Integrate the opt-in x64 pair implementation through 0d1f7e6

Preserved the main branch anonymous-memory changes and appended the three CPU 6 experiment records. The retained switches are -PairedLoads and -PairedStores. Stores require the shared load infrastructure. Both are off by default, including normal host builds. SP writeback stores stay scalar. The later profiling and displacement experiments remain on their original branch.

## 2026-12-31 23:00:13 UTC+08:00 · Launcher developer mode

Added an opt-in, localized developer dialog with System, Apps and Diagnostics sections. Save validated per-profile options atomically, keep edits inactive when disabled, and show both network policies on the launcher while enabled. Build fresh argument lists and child-only environment overrides for each launch. Isolate the full service volume, enforce real-time networking, and keep the normal compatibility clock and launch defaults when disabled. Record opt-in traces with bounded session logs and export the latest app and system logs separately.

The x64 launcher built with zero warnings and errors. Tested settings persistence, reset, disabled defaults, malformed values, argument and environment mapping, network clock constraints, and ZIP contents. Exercised all three tabs in an isolated WinUI profile and confirmed save, restart, disable and reset. Launched TapLamp at 390x844@1 and verified the actual service trace, disabled clipboard and notifyd, and window arguments. First run, logo persistence, hardware rescan, IPA installation, update and archive checks passed. Did not cold boot the full system, connect a guest to an external network or benchmark acceleration.

## 2026-12-31 23:01:00 +08:00 — Enable x64 paired accesses and bring over dispatch tests

This supersedes the previous opt-in setting. Both the normal host build and the standalone Unicorn build enable paired loads and stores on x64. Use `-PairedStores:$false` for loads alone or `-PairedLoads:$false` for the scalar baseline. Both switches affect the archive cache key. Stores depend on the load patch for the page-span check. ARM64 builds keep their previous paths. The CPU 6 implementation ends at 0d1f7e6, including the scalar SP writeback guard. The normal x64 `-Test` path now runs both pair regression programs in every mode.

Selected only the CPU 5 tests and diagnostics from 7104e91. The ring tests and slot accounting check the existing two-way jump cache. The optional `-ProfileSlots` archive requires a separate x64 `-Output` and the test link adapter. For coverage, link it with `iNT/tests/build-dispatch-guests.ps1 -ProfileBudget` and run `unicorn_guest_coverage.py`. Normalize CRLF on a temporary copy before applying the budget patch. No diagnostic counters were added to the production host. The cycle runner records logical CPU affinity and alternates the process order.

The default build passed ten native tests covering budgets, launchd, both SVC paths, shared TLB, store exits, comparisons, indirect branches and paired loads and stores. Load-only and scalar builds passed the indirect and both pair tests. The BR/RET phase and ring checks passed. Foundation and headless TapLamp passed slot accounting, including the TapLamp pixel assertion. The cycle runner completed two pairs each on logical CPUs 10 and 6 for System and Foundation. These were functional checks only. The standard x64 engine also passed Foundation, Dispatch, System and TapLamp without the diagnostic adapter. No full system boot was measured.

Only this log overlaps the Perf 2–5 worktrees by path. The production and diagnostic patch sequences both applied with the Perf 5 hotpaths patch in isolated indices. The temporary guest budget patch applied against all four engine copies. The Perf 4 changes already present in main are preserved.

## 2027-01-01 02:02:13 UTC+08:00 · HomeKit metadata on first launch

Seven homed workers in the local widget-logs9 capture reached the same HomeKitDaemon trap at image offset 0x124b090 after both current and built-in HAP metadata resolved to nil. The dyld cache provides the implementation. The separate plain-metadata.config resource was missing from the extracted system root. Include the original resource in the Phase 5A manifest and in full or targeted service extraction when the firmware supplies the HomeKit daemon.

Verified with a temporary ARM64 guest calling HMDHAPMetadata.makeBuiltin against the original D27AP 24C69 framework in an isolated root with writable temporary storage. Without the resource it returned nil (exit 3). Adding only the original OS file returned an instance (exit 0). Running phase5a_services.py with --launch-daemon com.apple.homed against the matching IPSW restored the missing resource and the guest passed again. Existing roots need this refresh. Passed 30 firmware and 91 Phase 5A offline tests. No full boot or daemon lifetime measurement was performed.

## 2027-01-01 02:02:22 UTC+08:00 · Rotate x64 translation cache regions

The current x64 translator flushed the whole arena when allocation failed. Divide arenas with at least 2 MiB of usable space into four FIFO regions and reclaim only the oldest on overflow. Walk its TBs in reverse allocation order, remove hash, page, direct-link, jump cache and host-PC references, and drop the dispatcher's previous block before resuming. Keep explicit flushes and small-arena fallback. Look up fault PCs across the full reservation. Give out-of-execution cache requests an exception frame so a full arena returns a recoverable error.

Built the pinned Unicorn archive and ran regions, budget, SVC, SVC results, indirect branch and shared TLB tests. A 4 MiB guest regression forced 74 rotations, retained a recent block across the first rotation, retranslated the oldest, and checked direct branches, exact load fault PC, explicit flush, revocation and replacement. This checks cache behavior. The historical 17.9% estimate has not been measured in a new system boot.

## 2027-01-01 02:04:29 UTC+08:00 · Reduce first-contact waits on the boot IPC path

The archived analysis in docs/phase5a-ios-status.md records 30.314 seconds spent attaching the installd proxy in run 119. Runs 123/124 and 125/126 found shorter first pipe round trips with ready receivers, with inconsistent overall startup progress. The existing server reserve was opt-in and synchronously created each replacement on the dispatch path. For expanded launchd boots, prepare up to eight one-use pipe servers in the background and replace each assigned slot asynchronously. Keep bootstrap checks, direct creation on an empty reserve, the host override, small-session defaults and the older bridge ABI. Scheduling experiments on ordinary services do not cover the initial proxy wait.

Record monotonic host times inside opt-in WSM route snapshots. The offline report joins complete requests and replies by grant serial, attributes the actual reader, and separates queue, service and return time. It leaves durations absent for incomplete, ambiguous or older records. No service is skipped and the caller still needs its real reply.

Verified the x64 Release bridge and native port tests including service bootstrap, hybrid notification and status batches. Passed 49 bridge, 55 standard IPC, 93 collector and 23 wait analysis tests. The optional no-default-features IPC unit-test build failed on missing PartialEq for the existing HID Input type. The bridge itself built with that feature selection.

In six alternating pairs of the expanded_boot_rpc_queued_before_service_start fixture, each arm queued 384 requests before creating the receiving task, transferred the listener and verified each reply over real private pipes. With host route tracing, median kernel enqueue to reply dequeue was 547 microseconds with the reserve disabled and 467 enabled. P95 was 1342 and 619 microseconds respectively, with request queue P95 at 754 and 455 microseconds. This controlled sample excludes guest initialization. No full-system boot was run here, and the historical 99.86-second lsd request and impact on first frame remain unverified.

## 2027-01-01 02:05:55 UTC+08:00 · Match HID event equality across IPC feature sets

The headless IPC build defines its own Input enum. It lacked the PartialEq implementation already derived by the desktop equivalent, preventing the pending-key queue assertions from compiling. Derive the same trait on the fallback type. The queue, event fields and tests are unchanged.

The Release IPC suite passed all 55 tests both with and without default features. All 49 Phase 3 bridge tests passed with the headless dependency.

## 2027-01-01 02:08:27 UTC+08:00 · Optional dyld startup history for translated iOS processes

Added opt-in recording and precompilation to the Windows x64 host. Sample the existing startup budget polls and atomically publish up to 128 distinct offsets per executable. Check the current loader's SHA-256, executable UUID, file length, checksum, bounds, alignment and instruction sections before requesting any translation. No guest or host code is stored. Pass the two directory settings through the host worker environment only. Skip service-policy images where code hooks can be added after load.

Reuse normal segment mapping, CPU configuration, interrupt hooks and budget checks. A worker reads the file during setup, then receives exclusive access to the mapped engine while the main thread prepares services, system version and sysctls. A Windows event enables immediate handoff during this short window. Cancellation and join precede any further mapping, execution or engine teardown. Startup can still wait for an outstanding read or request. See [testing instructions](iNT/docs/TESTING.md#optional-dyld-precompilation-on-windows-x64).

Built the optimized x64 host with the locally rebuilt Unicorn archive. The module boundary test and standalone hello (exit 42) passed. All three startup regressions passed against the 24C69 firmware with --require-prewarm. Four fresh dispatch runs prepared 387 of 512 requested candidates in the last test. Both budget stops and normal libSystem results were preserved. The test exercised missing, truncated, oversized, corrupt, stale, duplicate, unaligned and out-of-range histories.

Separately recorded original xpcproxy, lsd and installd from 24C69 without a system session, offline, stopping each after one million guest instructions. Six alternating process pairs per image produced the following observations. Times include Windows process creation and exit. The host was shared with other builds. These figures establish neither service readiness nor full boot acceleration.

| Executable | Prepared blocks per replay | Median default ms | Median replay ms |
| --- | --- | ---: | ---: |
| xpcproxy | 128 in all six | 76.95 | 71.58 |
| lsd | 114, 125, 128, 128, 128, 128 | 77.43 | 73.27 |
| installd | 128 in all six | 80.41 | 77.71 |

The feature remains disabled by default. Full System Mode boot and worker propagation were not exercised.

## 2027-01-01 02:10:00 UTC+08:00 · Reuse generated x64 integer bodies across system workers

Added an optional single-producer native body store in an anonymous Windows section. Direct boot workers inherit only a read-only handle. The engine checks the guest words, PC, flags, local exit and instrumentation after normal fetch and decode. It copies only eligible integer bodies before the direct jump, rejecting RIP-relative constants and generating the poll, branch and return locally. Immutable slots use release/acquire publication and last only for the boot session. See iNT/docs/TESTING.md for the host switch and coverage.

An initial poll overflow exposed a missing constant pool for far calls. The reader now creates and finalizes its own pool. Built the pinned x64 archive. A separate Windows reader verified three first-pass hits including BL, two after changing one word, zero with a code hook, read-only access, linked execution, budget stops and execute revocation. Regions, budget, indirect, SVC, SVC result and shared TLB also passed. No full-boot hit rate or speedup inferred. The feature stays off by default.

## 2027-01-01 02:12:05 UTC+08:00 · Protected per-thread Mach exception ports

The 24C69 ContentIndex initialization in searchd reads the previous handlers, then installs a local EXCEPTION_IDENTITY_PROTECTED handler with 64-bit codes for bad access and software exceptions. The complex 60-byte thread_set_exception_ports request (3613) previously failed header validation with 0x10000010. Accept and validate that MIG layout, retain local send rights per thread and return the grouped actions to thread_get_exception_ports. The translated ARM64 scheduler now stops a thread on invalid memory access and sends a protected message with its thread ID and a task-local identity token. A successful send-once reply retries the original instruction. Rejection, abandoning the right and discarding a short receive preserve the underlying fault. Checked the wire layouts against [XNU thread_act.defs](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/thread_act.defs) and [mach_exc.defs](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/mach_exc.defs).

Scope is local protected handler registration and EXC_BAD_ACCESS dispatch in the translated engine. The software mask can be saved and restored, but this does not add Unix signal generation, exception state editing, swap RPCs or cross-task exception handling. Unsupported behaviors and nonlocal ports are rejected.

The x64 optimized host built with four existing imeCaret warnings. Nine runtime tests passed including a new two-thread ARM64 guest exercising handler isolation, rights, partial removal, recovery after page repair and three failure cases. A separate 24C69 libSystem guest reproduced 0x10000010 before the change and passed set/get after it. The original searchd with networking off failed the same call and exited with UC_ERR_WRITE_UNMAPPED on the old host. The new host installed the port and reached a wait at the 7.5 s test limit. In a separate reduced system root with the HomeKit data model, the original homed opened plain-metadata.config and continued until the 30 s limit. A minimal root without the model failed earlier with an unrelated schema error. These standalone runs do not establish full launchd boot, service readiness or a CPU saving.

## 2027-01-01 02:22:22 +08:00 — Repository discovery and compatibility

Made the root README English-first and retained the Chinese guide with reciprocal navigation. Linked a compatibility page to measured Phigros playback and distinguished upstream macOS login from local desktop support. Updated the GitHub description and 15 topics to identify the platforms and runtime mechanisms. Verified metadata by reading it back, checked local link targets and matched all ten PowerShell blocks across languages. Documentation only. Runtime tests were not repeated.

## 2027-01-01 02:23:33 UTC+08:00 · Phase 5A integrated verification on Windows x64

Checked the five startup items against npu at 21ed2bf and the separate CPU and scheduling experiments. The previous shared file mappings did not share generated code, and increasing one translator's capacity still left it subject to a full flush. Integrated the IPC changes, native bodies, history, service extraction and protected exception handling through e7e00ad. Bind the callback and exception hooks before the optional handoff to the precompiler.

Verified the local D27AP 24C69 system version and launchd database against the matching IPSW. The targeted HomeKit extraction added one missing file to .local/phase5a/apps-24C69 and reported four of four supporting files present. Firmware and data volumes remain outside Git.

The first diagnostic attempt lacked the timezone directory required by tzinit and stopped with child status 2. Repeated the capture with the documented log and user directories on a new data volume. A 70-second training run on the pre-service-merge host created 179 history files. Replayed them on the integrated host with the read-only native body cache enabled. Both runs used full services, fresh skip-setup data, networking off, 144 process slots, the ordinary clock and a headless 390x844@3 panel. Training used metrics and replay used tracing. The runs are unsuitable as paired performance samples.

| Area | Evidence from the 180-second replay |
| --- | --- |
| Service exits | One searchd image (163) and one homed image (210). Registration 3613 returned zero at searchd line 4094. Neither worker reported the earlier fatal diagnostic or restarted during observation. The standalone HomeKit test separately checked metadata access. |
| Request latency | All 13 traced lsd (106) to installd (237) requests had replies dequeued. Median 5.426 ms. The first request, serial 43102, was the longest at 12.981690 s. It spent 10.579433 s queued, 2.401890 s with the receiver and 367 microseconds in the reply queue. The next twelve were at most 22.281 ms. Initial service startup still dominates. |
| Cache reclamation | The native regression observed 74 region rotations and retention of newer blocks. No full-session percentage reduction was measured. |
| Machine code | The root published 4,856 native bodies. 342 worker reports counted 618,383 reuses including repeat translations and exec transitions. Forced exits may omit reports. |
| Asynchronous preparation | 485 worker image reports, 458 with candidates and 433 with completed requests. Prepared 53,057 of 57,944 candidates. These counts do not establish later execution or time saved. |

Local evidence is in .local/dec-replay/phase5a.json and routes.json. The latter was generated with iNT/tests/boot_ipc_waits.py. Target images verified. The run reached the configured time budget (exit 125) without panel output. First frame, interaction, eventual service lifetime and a causal speedup over historical timings remain unverified. No residual test host was observed.

Quick, the x64 iNT build and offline regression, 55 IPC tests, 49 bridge tests, C ABI interoperability, 93 collector tests, 23 wait analysis tests and 30 firmware tests passed. The offline suite skipped eight sysroot-dependent network checks, four external IPA checks and the clipboard check blocked by CreateWindowStationW error 183. Three additional 24C69 dyld tests passed with required precompilation, including isolated xpcproxy, lsd and installd launches. Each of those three prepared 128 blocks. The separate dispatch test prepared 500 blocks over four fresh processes.

## 2027-01-01 02:31:11 UTC+08:00 · Merge npu into main

- Integrated local npu (5a63030) with main (65cd488), preserving both branches' unpublished commits and the complete walkthrough history.
- Kept NPU packaging alongside the existing paired load and store switches. Included both sets of Unicorn patches in archive invalidation and build order so changes to either branch's inputs trigger a rebuild. Kept both regression suites in the x64 test path.
- Verified paired accesses, cache rotation, native body reuse, six Core ML tests and ARM64 inference on Intel AI Boost. The launcher build, support and developer checks and 30 Phase 5A service tests passed.
- The broader x64 test run skipped the Win32 clipboard check after CreateWindowStationW returned 183. The in-memory adapter passed. Zig exited with code 5 during the desktop input build, which compiled and passed when the remaining checks resumed from that step.

## 2026-12-31 22:31:04 +08:00 | Phase 5A Perf 5

Reduced the Windows x64 Unicorn code buffer fault batch from 4 MiB to 1 MiB. The change in batch size also applies to other x64 translators. Idle reclamation is limited to the existing bounded System Mode daemon caches. After an actual flush the owning thread checks the single-region cursor at its next idle wait outside uc_emu_start. It decommits only the private executable tail in the same reservation beyond the live code batch. It never forces a flush, changes the cache size or shares translated code across processes.

Compared this branch with 94d840c in separate x64 release builds on Windows. Each 24C69 run used a fresh copy of the same stopped data volume with 9,357 live owner records rebound, 192 slots, idle exit, clock divisor 3, network off and a 390x844@3 GPU window. Used the first launchd clock and the 64th metric-spawn timestamp, converted from guest ticks. Took the first host sample at or beyond that launch and closed the window about three seconds later. Both runs exited cleanly. This single pair measures early startup only. All 39 ARM64 runtime tests passed on both builds.

Ran B then A. A took 25.851 seconds and B took 25.115 seconds. Both samples had 64 spawns and 47 live hosts. Aggregate private commit fell from 4,314.73 to 4,293.21 MiB. This 21.52 MiB difference is small relative to variation between baseline runs. The candidate waited for host commit headroom before starting.

Linked tests/unicorn_jit_commit.c against the stock archive with IUWP_BASELINE and the modified archive without it. In ABBA order both passes gave identical counts. Private executable commit above the initial sample went from 4.004 to 1.004 MiB for 128 translated blocks and from 16.016 to 15.039 MiB after 48,000 blocks. After a controlled flush and a short refill it went from 16.016 to 1.004 MiB. Both refill cycles produced correct guest register results and teardown released the region. Explicit flushes here exercise reclamation and are not representative of every daemon. The existing budget, launchd, svc, svc_result, indirect and shared_tlb tests also passed.

## 2027-01-01 02:35:27 +08:00 | Phase 5A Perf 5 compact daemon JIT

The previous Perf 5 build (63334d9) reduced allocation granularity, but each new translation block and its machine code still started on separate cache lines. Reuse the existing bounded-daemon selection on Windows x64 and align both to TCG's 16-byte code alignment. This saves padding while preserving the pointer tags and instruction patch alignment. On duplicate translation, rewind to the actual block address. The cache limit and guest scheduling policy stay the same.

Commit the bounded caches in 256 KiB batches. Other x64 translators keep 1 MiB batches and cache-line alignment. Align the fault to a batch relative to the reservation and clamp at the end on both paths. Keep the idle-after-flush trim and verify that the tail is private before decommitting it. The x64 patch now has its own build cache key and leaves the ARM64 host path unchanged.

Added the JIT fixture to the native x64 test build. The same ARM64 instruction stream checks register results, warm reuse, rollover at 144,000 blocks, explicit flush and refill, idempotent reclamation, invalidation of a rewritten block and teardown. Compiled the test with IUWP_LEGACY_LAYOUT for A and without it for B. Also ran the new library without opting in. The budget, launchd, svc, svc_result, indirect and shared_tlb tests passed with default storage and with temporary opt-in variants. Both x64 hosts passed all 39 ARM64 runtime tests on this branch.

Ran the 32 MiB fixture in ABBA order three times (six runs per build). Private committed executable memory above the initial reading dropped from 1.004 to 0.254 MiB at 128 blocks and from 15.039 to 11.004 MiB at 48,000 blocks. Median times for the first 48,000-block pass went from 89.12 to 90.32 ms and the warm pass from 2.60 to 2.33 ms. The 108,000-block set fit only in B. On its repeat the completion counter fell from 108,001 to 2 and median elapsed time fell from 230.70 to 4.60 ms. Keeping the whole set resident cost more at that point, 24.754 MiB in B versus 2.004 MiB after rollover and trim in A. This synthetic case deliberately crosses the old capacity boundary.

Compared 63334d9 (A) with this change (B) on the same pre-Perf-4 branch. Each Windows x64 release run used 24C69, a separate copy of the stopped data volume with 9,357 live owner records rebound, 192 slots, idle exit, network off, clock divisor 3 and a 390x844@3 GPU window. Measured elapsed time from the first launchd clock to the 64th metric-spawn. Sampled aggregate private commit at the first host poll reaching that marker. Queried private committed executable read/write regions in those processes immediately afterwards. That scan takes about a second and includes other executable allocations. This is an early startup sample and cannot establish first-frame latency, steady-state memory or input responsiveness.

One complete A/B pair reached exactly 64 spawns in both samples. A took 20.042 s with 48 live hosts, 4,103.36 MiB private commit and 1,210.12 MiB private executable read/write commit. B took 17.855 s with 46 hosts, 4,140.46 MiB and 1,179.18 MiB respectively. Aggregate private commit rose 37.10 MiB even as the executable total fell 30.94 MiB. Different live counts and launch progress make this inconclusive for total memory and speed.

In the reverse pair B reached 64 in 22.238 s with 47 hosts, 4,113.28 MiB private and 1,213.68 MiB executable read/write. Low system commit headroom ended that run before the second snapshot and ended A at a host sample of 63 spawns. A also overlapped another iuwp process. All four hosts closed normally. Excluded the incomplete pair from the comparison. Another active System Mode session left insufficient headroom for the replacement run. No claims about the combined Perf 4 and Perf 5 configuration follow from these samples.

## 2027-01-01 02:47:56 +08:00 | Integrate Perf 5 with the recycled x64 translation cache

Merged Perf 5 (55f8953) into main (871a51d) while retaining the paired access tests, native body reuse and region recycling. The original single-region trim guard would have disabled reclamation for the four-slice cache on main. At the first idle wait after a full flush, check the allocation lists beyond the active slice before trimming. A wrapped cache can still have live translated blocks there, in which case the tail is preserved. Added a delayed idle callback after wrap to the JIT regression test.

Built and linked the merged Windows x64 host with paired loads and stores enabled. All 40 runtime tests and all 11 Unicorn tests passed. Additional temporary fixtures exercised a compact reader of ordinary native bodies and 58 compact region rotations. The merged JIT fixture kept the live slices after rollover and released 33,292,288 bytes after an explicit flush and short refill. The earlier standalone Perf 5 performance figures do not measure this combined build.

## 2027-01-01 02:37:55 UTC+08:00 — Preserve Class C on protected boot-volume creates

The 24C69 full-service trace recorded 1,080 unsupported Class C creates by lsd across 21.75 seconds. In the no-passcode guest session, C and D are both accessible. Store the requested class with the volume file identity on creation, retain it through rename and reopen, and use the same metadata for fcntl and getattrlist. This models guest metadata only. Raw access, unsupported classes and class changes still fail. The owner flag requires snapshot format 9 only when C is present. Older snapshots continue to imply D.

Release x64 compiled. SystemRoot boot data, identity, and real-submission-required tests passed. The next fresh 24C69 run recorded two successful /var/mobile/tmp/ls-* creates with zero such failures through the application scan. The first installd RPC still took 11.620 s queued and 2.245 s in the receiver. Added persistence tests for the version transition and invalid legacy flags for the integrated native run.

## 2027-01-01 02:38:24 UTC+08:00 — Integrate boot-volume support with main

Merged the x64 paired access and demand-backed memory baseline from 871a51d. Preserved both work logs and checked the five code and test files against main before combining the pending IPC work.

## 2027-01-01 02:36:40 UTC+08:00 | Preserve unrelated TLB entries during small data mapping churn

The replay of lsd PID 106 to installd PID 237 (serial 43102) spent 10.579 s queued and 2.402 s in service. Before receiving that first request, the new worker scanned 102 application Info.plist paths and exchanged repeated 32 KiB out-of-line messages. Mapping and unmapping even a single 16 KiB file page used to flush all software translations through both the RAM operation and the memory listener.

Opt the x64 iOS virtual-TLB engine into invalidating only the affected physical pages for whole, non-executable one- or two-page identity RAM mappings. Check both main and victim entries to cover top-byte aliases. Keep normal memory-dispatch rebuilding and code retirement. Preserve broad invalidation for split regions, permissions changes, dyld slots, snapshots, large pages, busy tables needing growth and other engines. This leaves guest IPC and service ordering intact.

Rebuilt the x64 Unicorn library and host in an isolated tree. The shared-TLB regression passed, including unrelated fill retention, two-page tagged and plain reads and writes, pointer-backed unmap, read-only remap, split mappings and a non-identity dyld alias. A separate ARM64 probe read and parsed the 102 logged application plists in order three times against 24C69. This verifies the workload locally. End-to-end queue timing remains unmeasured on the changed engine.

## 2027-01-01 02:38:38 UTC+08:00 — Integrate scoped virtual TLB invalidation

Combined 01d99dc with the paired access build and Class C changes. Retained the default Unicorn invalidation for executable, partial and non-identity mappings. The standalone translation regression passed on the feature branch. Integrated compilation and full-service timing follow below.

## 2027-01-01 02:45:18 UTC+08:00 — Keep active indexing RPCs out of idle trims

In the full 24C69 capture, installd emptied a 100 MiB working set while waiting for a container reply, and lsd was trimmed repeatedly during its scan. Sample audited boot requests and replies at the existing idle interval for these two roles. Keep the incoming request counter separate so idle-exit demand accounting stays unchanged. A quiet interval with no RPC progress still allows the existing low-memory fallback.

The x64 native memory suite passed with the hello fixture. It covers active and stalled indexing workers, an ordinary worker, and Class C metadata reload and rejection. The initial invocation in the isolated build lacked the hello Mach-O and was rerun with the fixture. In the Class C-only cold run lsd published the csstore and replied to SpringBoard after 435.37 s of waiting. Two chronod workers then hit unimplemented msync immediately before aborting.

## 2027-01-01 02:47:55 UTC+08:00 — Flush shared file mappings for Chrono and SpringBoard

After LaunchServices answered, SpringBoard waited on com.apple.chronoservices. Two chronod instances successfully created a Class C widget cache, truncated and mapped 32 KiB, then both got ENOSYS on msync of the first 16 KiB and aborted. The diagnostic boot was stopped after 946 s without a panel. Added msync and its noncancelable entry using the address and hole checks in XNU bsd/kern/kern_mman.c. Pin the original Windows file object for writable views, coalesce only contiguous aliases of that view, initiate mapped writeback and wait on the file for synchronous calls. Reject unsupported invalidation and eviction options. Anonymous objects and private snapshots have no disk writeback.

The combined x64 build passed the ARM64 sharedfile case (offset, partial unmap, close, malformed flags, both syscall forms), three SystemRoot tests and eight translator suites including pair faults, the virtual TLB, regions and native bodies. In six alternating paired Foundation probes parsing the same 102 manifests three times, scoped invalidation changed the median from 652.67 to 645.93 ms with matching checksums. The small difference is within run-to-run variation.

## 2027-01-01 02:53:40 UTC+08:00 — Reconcile the service fixes with the main JIT changes

Merged 1d814d2, keeping the idle code-region lifecycle separate from the boot worker working-set sampler. Both x64 patch inputs are included in the build signature. The already-running second cold boot uses 203ead1, before this integration, and therefore cannot measure the additional JIT change.

## 2027-01-01 02:53:47 +08:00 — Local cleanup

Removed 25 isolated launcher test profiles, two Phase 3 export check directories and the release incremental cache (51,171,892 bytes total). Checked for tracked files, links and nested repositories before removal. Preserved local worktrees, release packages and built executables. Verified the selected directories were gone and the tracked tree was unchanged before logging this entry.

## 2027-01-01 02:56:32 UTC+08:00 — Compare the cold installd request with the prior runs

Reconciled the concurrent local cleanup log. In the fresh 203ead1 run, route 62271 (lsd 115 to installd 272) took 13.356346 s queued, 1.905855 s in the receiver and 0.316 ms on return. All 63 requests through the application scan completed with a 3.814 ms median. Earlier cold runs queued for 10.579 and 11.620 s. Receive time improved in this sample but the queue did not. Three notifyd sends blocked during an approximately 2.56 s clock interval and launchd RPCs spanned multiple service launches under severe host memory pressure. No working-set trim occurred in installd before its first dequeue. Host load differed between samples.

## 2027-01-01 03:04:11 UTC+08:00 — Verify the Chrono writeback and rebuild against the current JIT

The second fresh 24C69 run received the LS replies in SpringBoard and liveactivitiesd. The latter replied to chronod 201, which flushed the relevance cache twice, renamed it into place and reopened it. The earlier chronod 122 failed before this path. No frame yet. SpringBoard then blocked on powerexperienced.resourceusage, with two queued 300-byte calls. With all 143 child slots occupied, launchd reported at least 16 trampoline failures for the provider. Stopped this isolated diagnostic after about 868 seconds. The next measurement uses the launcher's 192 process capacity.

Rebuilding both the JIT and scoped TLB patches uncovered a context collision at the shared engine header. Updated the JIT hunk to retain the two identity mapping flags. All nine combined x64 translator probes passed, including JIT reclamation, TLB, pairs, native bodies and invalidation.

## 2027-01-01 03:09:25 UTC+08:00 · Launcher storage management

- Added a localized storage dialog in setup and the support menu. It scans in the background, shows free space by location, opens folders in Explorer and reuses the location picker for future downloads and installations.
- Separate logical file sizes from disk availability because shared or sparse files can change the actual space recovered. List systems, persistent data, installed apps and uninstall archives separately. Skip reparse points and report partial scans.
- Restrict cleanup to the configured firmware filename and partial download plus launcher session logs. Require explicit selection and file review, block cleanup during launcher sessions, check file metadata again, and refresh usage after deletion. No recursive cleanup of user directories.
- Release build passed with zero warnings. The isolated storage test covered size accounting, a junction, cancellations, locks, changed files and selection boundaries. WinUI automation verified preview, cancellation, deletion and refresh with a temporary profile, plus logo persistence and device checks.

## 2027-01-01 03:11:10 UTC+08:00 — Integrate the tested runtime alongside launcher changes

Preserved the launcher storage work in 973feeb. The boot work changes no launcher files. With 192 slots, the x64 host built from the combined JIT and TLB patch series passed the ARM64 sharedfile and three boot tests. A new 24C69 full-service cold run retained the normal clock and recorded 63 successful lsd-to-installd replies by the extension scan. First queue 29.208447 s, processing 1.938730 s and return 3.508 ms. The xpcproxy spawn at 19:07:39.678 UTC and successful installd launch at 19:07:51.032 UTC account for 11.354 s of that queue. This run cannot substantiate a cold queue improvement.

## 2027-01-01 03:46:15 UTC+08:00 · Allow a real side-button wake before the first scanout

The 192-slot full 24C69 cold run reached powerexperienced and published the LS store. It still took 29.208447 s to dequeue the first installer request and 1.938730 s to handle it. The first primary clear arrived with no image before power-off. Reusing that index with the GPU and a clock divisor of three also ended without a panel frame. Previously an unpainted window could never deliver a side-button press.

Keep a verified compositor's initial completed clear and explicit power-off as a zero-sequence owner record. No pixel, touch epoch or paint is generated. Only its current HID subscription can receive a focused short press. Power-on, publication, unsubscribe and takeover invalidate the route. Added metrics for power transitions. Pointer, codesign with signed-probe and trust_ports tests passed, including cross-client rejection, stale generations and absence of scanout.

In .local/first-wake-boot a targeted F9 down/up on the test window logged sequence 0, a drained HID queue and a successful guest panel power-on. The separate full-screen failure is reproducible in worker 58. The compositor repeatedly requests unsupported 1170x2532 b3a8 surfaces before and after wake. This diagnostic used full services without the 8-bit display preference.

## 2027-01-01 03:56:26 UTC+08:00 · Cover the verified indexer image transition

Of the 29.208447 s before dequeue in the earlier 192-slot run, 22.385 s elapsed before the first installer outbound RPC. The transition from the last proxy clock observation to the new image's first clock included 4.33 s. Extend the existing normal-to-above-normal thread scheduling scope across image preparation and engine replacement only after the target service passes launch policy. Use the incoming credentials and the existing signed role checks for the two indexers on the expanded phone profile. On failure, RAII restores the prior scheduling state. Emit separate monotonic prepare, retire and publication intervals for successful execs in metrics and trace runs.

The x64 host built. Windows native-memory passed with new checks for slot count, service status, credentials, proxy identity and profile. The three guest system-data, identity and real-panel-submission checks passed. A change to live queue latency still requires measurement.

## 2027-01-01 03:56:57 UTC+08:00 · Match fresh full-service display volumes to the panel format

The real GPU run repeatedly rejected 1647534392 (b3a8) at the size of the panel. The existing scanout bridge implements BGRA8. Use the same standard-depth default as the daily profile for new full-service display volumes. The direct launcher creates a separate volume with initial directory parents and the Phase 5A collector records the display default. No job filtering or Setup and lock preferences are introduced by this change. Preserve existing volumes, explicit choices and headless defaults.

All 94 Phase 5A tests passed. The PowerShell wrapper parsed successfully and the direct preparation CLI created only the intended full-service settings against 24C69. Added coverage for the collector, the launcher, explicit choices, existing volumes and overlapping firmware paths.

## 2027-01-01 04:02:55 UTC+08:00 · Keep proxy syscall traces intact

The full GPU cold trace showed the early priority message splitting a posix_spawn line inside SETEXEC. Record the successful indexer elevation on the separate worker-exec timing line after retirement. Added checks for both a normal thread and the elevated state. This only changes observation of the transition.

The run before this logging correction used a fresh 24C69 full-service volume, skip-setup, BGRA8, GPU, 192 slots, clock divisor 3 and route tracing. Request 40964 from 112 to 222 waited 12.627289 s, was handled in 1.960199 s and returned in 0.000721 s. Exec preparation, retirement and publication took 13221, 86686 and 767 microseconds. The first outbound installer request arrived after 4.467348 s. Its 103 outbound round trips before the initial dequeue summed to 4.866889 s, including 2.123807 s to usermanagerd and 1.885891 s to containermanagerd. This is a single configuration with different timing and graphics options from the earlier run. It does not establish a speedup.

## 2027-01-01 04:27:02 UTC+08:00 · Verify full-service scanout and window paint on 24C69

Both isolated boots used 192 process slots, the GPU bridge, a 390x844@3 logical display, clock divisor 3, idle exit, networking off and trace collection. The first run used a new skip-setup volume with BGRA8. No side button was required. LaunchServices processed 119 apps and 353 extensions. The SpringBoard map request took 295.484892 s. The 64 completed lsd to installd round trips had a 5.0155 ms median, including the 12.627289 s first queue wait recorded above.

- .local/first-index-boot/phase5a.json verified the target images, first panel and window paint at 562.453 s. Worker 58 produced 238 scanouts. The initial lock fade-in had a maximum channel value of 2/255. A window close ended the run with exit 0.
- .local/first-contrast-boot/phase5a.json verified the same checks with the rebuilt main host and the reused test volume at 256.156 s. Worker 58 produced 193 scanouts. Sequence 2 in panel.bmp.contrast.bmp visibly shows a lock screen, time, battery and home indicator. The lossless lockscreen.png is available beside it. Window close returned 0. Worker 112 hit a guest private footprint limit, and the replacement lsd 148 reopened the persistent index. Memory limits remained in effect.
- The times are individual observations on a busy host. Neither run establishes Home Screen readiness, interaction, or a repeatable queue improvement. No guest credentials or passcode input were used.

The main x64 build completed with pwsh -NoProfile -File iNT/build.ps1 -Test (exit 0, .local/first-index-build.log). Its network and installation suites skipped 8 and 4 tests respectively. All 70 cache/system-root tests passed. The separate Phase 5A offline suite passed all 94 tests.

## 2027-01-01 03:05:39 +08:00 — JIT 2, share additional native bodies from verified boot workers

Added IUWP_BOOT_NATIVE_PRODUCERS as an optional companion to IUWP_BOOT_NATIVE_BODIES. The verified launchd translator keeps its original section. Two independent 16,384-slot anonymous sections add 12 MiB of bounded mapping capacity. The first eligible signed direct service and the first verified proxy worker each get a single write grant. Other worker views stay read-only. The host removes inheritance from peer handles and drops the grant if exec leaves the verified service role. An exited producer's section is never reassigned. Readers check launchd first and then exact-match peer records without waiting for incomplete slots. Per-engine hit counts identify the source and remain a subset of reuse totals. Production defaults are unchanged.

Ran nine x64 fixtures against the private instrumented experiment archive with a separate test-only no-op observer object for the stock counter ABI. The native fixture used four real Windows processes to verify restricted write access, distinct A64 instructions at identical PCs in all three sections, peer selection, mismatch handling, hook fallback, budgets, branch results and execute revocation. Regions, budget, SVC, SVC result, store exit, comparisons, indirect branches and shared TLB also passed. These are functional checks. Full System Mode results are recorded separately.

## 2027-01-01T04:18:45+08:00 — JIT 2 full-service A/B on 24C69

Ran B then A with fixed dyld history, launchd body sharing, fresh data and the full service inventory. Added reproducible test-only counters, paired worker analysis and records under iNT/docs/jit-2. Generated code changed from 11258.3 to 12915.65 MiB, rotations from 1199 to 1370 and the native copy rate from 3.454% to 7.908%. Both runs loaded SpringBoard but reached the 180-second time limit without a frame. Memory pressure, a saturated host table and heterogeneous core placement limit timing conclusions. No merge or production default change.

## 2027-01-01T04:47:19+08:00 — JIT 2 supplementary system panel pair

Isolated the 300-second GPU panel pair from the original full-service runs.
Checked the seed digest, live record count, service policy, guest clock and GPU selection.
Updated reporting for the guest clock divisor and recorded panel file timing and pixel range.
The two new publishers raised reuse from 0.230% to 6.058%, but the first panel file appeared 4.5 s later and both captures were nearly black (maximum RGB component 2 and 1). Even among the 195 matched proxy transfers, higher reuse coincided with a higher median elapsed time per block. P-core share also differed by 4.2 percentage points. The data support broader reuse without establishing any startup speedup. Neither run verifies an interactive desktop. Details and counters are in iNT/docs/jit-2.

## 2027-01-01T11:41:18+08:00 — JIT 2 compact native directory and x64 unit verification

Moved publication tags into a 64 KiB directory per session section to avoid pulling payload pages into a worker on ordinary misses. Check block eligibility before touching a reader view and skip the instruction and IR scan for occupied publication slots. Release publication, acquire reads, exact guest word checks, local IR validation and single-writer rights remain in place. Defaults are unchanged. Use matching builds across workers because the anonymous section layout changed.

Built regular x64 archives for c898165 and this change. All ten functional fixtures passed on the new archive, covering native sharing, launchd, budget, SVC, SVC result, comparisons, indirect branches, shared TLB, regions and store exit. New guards exercise inaccessible payloads, ineligible blocks, tag collisions, length and an initially zero tag. Ran the optional unit probe in 12 alternating pairs on each of LP 10 and LP 4. Both versions reused 612 out of 8,192 mixed requests. Fresh view resident pages fell from 4,608 to 600. Median mixed request thread cycles fell by 45.3% and 44.7% on fresh views and 22.9% and 18.2% on warm views. The warm root path was inconclusive on the P-core. See iNT/docs/jit-2/directory.md for methods and raw data. No system boot or merge in this step.

## 2027-01-01T12:32:26+08:00 — JIT 2 iDroid Lite system A/B

Put full-service tests on hold. Excluded the incompatible version 9 pilot and the interrupted full-service cold run. Extended the private bench to compare two JIT 2 executables with both peer publishers enabled, per-run volume clones, GPU output and trace verification. Added volume compatibility checks and optional worker engine timestamps. Verified the input guards and reproduced the historical metrics report.

Completed four serial iDroid Lite boots in ABBA order on 24C69 with the same version 8 seed, history, GPU bridge, service policy and 360 s budget. Both pairs captured the first nearly black backboardd panel earlier with the compact directory. Mean file creation fell from 309.35 to 236.63 seconds. Mean translation elapsed per block fell 8.46% while sampled CPU over the full interval rose 0.52%. All runs ended at the budget. No interactive desktop or window paint was verified. Available RAM was lower in both baselines. Recorded core placement, background work, commit pressure and disk minima in iNT/docs/jit-2/lite.md and accompanying CSVs. Left the branch separate with unchanged defaults.

## 2027-01-01T13:03:00+08:00 — Merge JIT 2 into main

Merged perf/jit-2 at 368b056 into main at 6aa1e1d. Preserved both histories in this log and retained the current scheduling, JIT commitment and paired load/store defaults. The shared native body directory filters misses before reading slot payloads. IUWP_BOOT_NATIVE_BODIES and IUWP_BOOT_NATIVE_PRODUCERS remain opt-in. No other experimental branches were merged.

The Windows x64 iNT build and offline regression passed with the existing four imeCaret diagnostics. Eight network cases requiring a system root, four external IPA cases and the system clipboard check (CreateWindowStationW error 183) were skipped. Native sharing, protected-page guards, tag collisions, JIT commitment, paired memory operations and 94 Phase 5A collector cases passed. The separate native probe retained 612 mixed reuses per 8,192 requests and the compare fixture passed 14,000 cases. Recomputed all three historical Lite reports from stored captures. No system boot was run for this merge, and full-service testing remains on hold.

## 2027-01-01 13:04:46 UTC+08:00 · Use Lite for all iOS System Mode work

Made Lite (iDroid) the sole active service profile for development, debugging, benchmarks, regression tests and acceptance. Full is on hold until explicitly resumed. Added project guidance for future agents, updated both entry guides, launcher notes and Phase 5A documentation, and kept past Full measurements separate from Lite evidence. Documented explicit profile selection for the JIT runner, the independent GPU setting and the legacy Full requirement in boot_acceptance.py.

Checked the documented flags, report field and new local links against the repository. Documentation only. No executable defaults, guest data or test results changed.

## 2027-01-01T13:11:47+08:00 — Enable JIT 2 by default on the x64 System Mode host

Launchd now shares native integer bodies when the host setting is absent. Verified service launchers also reserve the two peer sections by default. IUWP_BOOT_NATIVE_PRODUCERS=0 restricts sharing to launchd and IUWP_BOOT_NATIVE_BODIES=0 disables all sections even when peers are explicitly requested. Explicit values other than 1 still disable that setting. Preserved the existing signing and handle checks. Pinned peer publication in the A/B harness to keep other experiments on their previous baseline.

Rebuilt the x64 host with the four existing imeCaret warnings. The native sharing fixture passed. Three isolated 14-second Lite starts on fresh 24C69 volumes verified the idroid profile and service registration. With both variables absent, workers reported 38,870 peer reuses. With peers disabled the host and workers reported the root mapping and no peer views. A separate nonzero publication assertion failed because launchd published zero bodies in that interval. Mapping and hit counts were checked separately. With the master switch off and peers explicitly requested, no native mapping was reported. All three runs ended at the configured budget. These checks establish switch behavior only.

## 2026-12-31 22:30:15 +08:00 | Phase 5A Perf 2

Added a single-entry cache owned by the boot child table for repeated small signed service launches. Each launch still opens the mounted file, compares every byte of the selected slice, requires the same immutable trust object and guest path, and checks caller and launch policy afresh. Extensions with external verification inputs, apps, large images and non-service launches bypass reuse. This reduces repeated initialization work without suppressing launches or changing guest crash policy.

Compared this branch with 94d840c in separate x64 release builds on Windows. Each 24C69 run used a fresh copy of the same stopped data volume with 9,357 live owner records rebound, 192 slots, idle exit, clock divisor 3, network off and a 390x844@3 GPU window. Used the first launchd clock and the 64th metric-spawn timestamp, converted from guest ticks. Took the first host sample at or beyond that launch and closed the window about three seconds later. Both runs exited cleanly. This single pair measures early startup only. All 39 ARM64 runtime tests passed on both builds.

A then B reached spawn 64 in 22.946 and 21.041 seconds. The first samples contained 48 and 47 hosts with 4,340.19 and 4,360.06 MiB private commit. Both runs had 45 observed proxy launches among the first 64. Their median check_us fell from 188 to 154 microseconds and the total fell from 8.83 to 7.77 ms. That difference accounts for only about one millisecond. Scheduling variability dominates the overall time comparison.

Ran tests/service_image_cache.cpp with the prepared root and /usr/libexec/xpcproxy. The fixture rejects stale trust and changed content. Five repetitions yielded 25 batches of 128 opens per arm. Median batch time was 128.785 ms for original parse and verification and 126.109 ms with reuse. Smaller trial batches changed direction under different loads. This is a small local saving. The underlying guest service exits still need separate diagnosis.

## 2027-01-01 13:09:10 +08:00 | Phase 5A Perf 2 service opens relative to the firmware mount

The first Perf 2 change reused verification results but still walked the host path from the drive root for each launch. The boot child table now uses the existing MountRoots and Path resolver for launchd services on the firmware mount. The validated host directory handles stay open for the table lifetime. Guest directories and the file are opened afresh relative to the root, with reparse and alias checks on the selected handles. The child still receives the pinned file. Every inspection hit still requires the entire selected image to match under the same trust object and guest path. Application helpers, application containers, extensions and ordinary launches retain their existing paths. No guest executable names select this optimization.

Added a standalone service_image_cache check to the test build. It exercises missing mounts, root changes, replacement of a guest directory, invalid components, aliases and recovery after an alias is removed. The optional signed-image fixture also checks changed bytes and missing trust. Pass a prepared firmware root and a service path to compare the old and new open paths with identical inspection reuse. Across three ABBA cycles of 128 opens per batch, median batch times in ms were 111.44 to 31.78 for xpcproxy, 96.66 to 20.61 for dirs_cleaner and 201.06 to 121.63 for usermanagerd. The 39 ARM64 runtime tests passed on each host.

Compared the previous Perf 2 x64 release host at 8607003 (A) with this branch (B), independently of newer main changes. Used 24C69 and four fresh copies of the same stopped volume, rebinding 9,357 live owner records on each. Kept 192 slots, idle exit, clock divisor 3, network off and a 390x844@3 GPU window. Timed the first launchd clock to metric-spawn 64. Summed open_us for the first 64 launches including 45 proxy launches per run. All runs closed normally and no other iuwp host was observed.

| Run | Seconds to spawn 64 | Open total (ms) | Median open (us) | Sample spawns / live hosts | Private commit (MiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| A1 | 19.592 | 144.421 | 2355.5 | 64 / 47 | 4314.74 |
| B1 | 18.839 | 38.648 | 527.5 | 64 / 48 | 4245.38 |
| B2 | 19.982 | 34.948 | 524.5 | 65 / 48 | 4383.14 |
| A2 | 20.159 | 142.178 | 2294.5 | 65 / 48 | 4452.65 |

Mean open time across 64 launches fell from 143.30 to 36.80 ms (74.3%). Mean time to launch 64 fell from 19.876 to 19.410 seconds (2.3%). The open savings explain only part of that difference. Summed create_us rose from 1,921 to 2,013 ms. Two pairs cannot establish a reliable overall speedup. The first host poll at or after the marker averaged 4,383.70 versus 4,314.26 MiB, with varying live counts. These early samples do not measure steady-state memory, first-frame time or input latency.

## 2027-01-01 13:12:21 +08:00 | Integrate Perf 2 service initialization

Integrated Perf 2 (04b74cb) with main at 973feeb. Service launches can reuse the pinned firmware mount and verified image facts. They still reopen guest components and compare the selected executable bytes under the same trust object. Application and extension handling stays on the existing path. Preserved both histories in this log.

Built and linked the merged Windows x64 host and passed all 40 ARM64 runtime tests. The service image fixture passed the mount, replacement, alias and invalid path checks. It also verified the xpcproxy, dirs_cleaner and usermanagerd firmware samples with the changed-content and missing-trust checks. These integration checks did not measure boot performance.

## 2027-01-01 13:13:07 +08:00 | Reconcile local main with the published Perf 2 merge

Integrated the published Perf 2 merge (c8e3a01) with the local main history. Preserved the local scheduling and JIT changes, retained both walkthrough histories, and verified that the integrated service image fixture passed on temporary mounts and three signed firmware samples. The other local commits remain separate from the published Perf 2 merge.

## 2027-01-01 13:16:30 UTC+08:00 · Developer-only system service profiles and launch controls

- Ordinary launches use Lite (iDroid). The developer dialog selects Lite, experimental Full or a custom policy. Disabling developer mode retains the chosen profile while restoring the normal launch plan. Preserve legacy Full and app service settings, existing Lite and Full volumes, and give each custom policy path a separate data volume.
- Map the system controls to wsapple.ps1 and the native boot interface. Lite always requests idle exit. GPU policy is separate from the service profile. Added display and capture modes, execution limits, session-only guest and system environment entries, CPU and IPC controls and x64 translation sharing. An explicit --trace-boot-ipc request enables boot IPC tracing after inherited private session flags have been removed.
- Give app launches automatic, private in-process, isolated and disabled clipboard choices and automatic, original or disabled notifyd. Private boards select UIKit as required by the app CLI.
- Verified a warning-free Release build, developer plan and migration tests, support and storage checks, and isolated WinUI automation with a prepared 24C69 system root. Confirmed the normal Lite view, Full selection, saved settings and return to Lite. Two offline smoke boots used independent temporary volumes and reached launchd. Only Lite enabled the iDroid policy and automatic idle exit. Both stopped at the requested 50,000-instruction limit (exit 125), before SpringBoard.

## 2027-01-01 13:36:20 UTC+08:00 · Push after every commit

- Documented automatic pushes and remote verification in AGENTS.md so the workflow also applies to clones without the local post-commit hook.
- Kept the existing hook enabled for this commit to publish the 25 pending main commits together with the workflow update. Use normal pushes and preserve remote history on divergence.

## 2027-01-01 13:41:48 UTC+08:00 · Publish Windows snapshots

- Publish tested main builds through github-actions[bot] with a unique snapshot tag and Latest status. Check main before publication, verify both checksums and keep write access in the release job.
- Generate Markdown with build provenance, recent commits, comparison and package guidance. Use stable-only history for version tags. Teach the launcher to order snapshot revisions between stable versions and verify the downloaded revision.
- Use runner.temp for build tests to avoid the short user profile alias seen in failing hosted spawn tests. The targeted test passed locally with ordinary and long paths. Hosted confirmation is pending.
- Checked both metadata paths, YAML parsing, launcher build (0.1.3.48), support and update tests locally.

## 2027-01-01 13:43:57 UTC+08:00 · Complete release history

- Generate Changes in the publishing job using the most recent published GitHub release across channels. Ignore drafts and bare tags. Include all commits and merges without a count limit.
- Compared generated commit links against git rev-list v0.1.3..f59c3c2. All 59 commits matched, including 14 merges. Parsed the workflow YAML successfully.

## 2027-01-01 14:30:42 UTC+08:00 · Unified WSUAP distributions

- Combined the tested hosts and launcher under WSUAP/ for portable updates. Staged a self-contained MSIX with the same runtime, PowerShell and CRT. Reused hash-verified v0.1.3 dependencies for Python, firmware extraction and GPU support.
- Replaced the split v0.1.4 downloads after comparing GitHub digests against local artifacts. Preserved Changes. Checked both archives, the embedded Python CLI, CMS signature and original publisher fingerprint. Did not install the MSIX or change Windows trust.
- Configured a separate same-subject Actions signing certificate because the original key is non-exportable. Only push signing receives the two repository secrets. Publish the public CER and checksums. Future installs need to trust the new signer.
- Selected the VS 2026 Windows runner for .NET 10 MSBuild. Parsed the workflow and scripts and checked release notes and launcher support locally. Earlier hosted IPC timeouts and the new hosted signing path still need CI verification.

## 2027-01-01 14:29:39 +08:00 — Update the Safari branch to the current Lite runtime

Merge main into the isolated Safari branch for the latest Lite host, IPC bridge and Phase 5A runner. Retain the new deferred-page path for small allocations alongside the existing contiguous sparse arena fault path. Checked the conflict resolution against main and retained both histories. Runtime tests follow with the paired bridge and host.

## 2027-01-01 14:56:05 +08:00 — Transfer live Mach semaphores through the system bridge

Promote the local semaphore on first export to a private shared page. Migrate parked waits and serialize permit grants with a per-object Windows mutex. Keep the transport address for forwarding, consume moved rights only on successful enqueue, and retain a reference for each wait and queued descriptor. The bridge capability check prevents old bridges from silently copying semaphore state. A shared page supports 672 waiting threads, with a 2 ms polling deadline while a remote grant is possible.

All 55 Rust bridge tests passed. Both trust_ports and --service-bootstrap passed with the paired x64 bridge. The new test covers a rejected double move, an already parked waiter, bidirectional permits, signal-all, last-right transfer and destruction while a waiter holds the object.

The sf7 trace boot reused a private clone of the Lite stock volume with networking off, divisor 4 and 192 slots. Verified serviceProfile=idroid, windowPaint and exit 0. MobileSafari processes 287, 328 and 360 started WebContent but received SIGKILL before the address field appeared. Retesting with divisor 10 on the same volume.

## 2027-01-01 15:13:44 +08:00 — Forward received IOSurface leases through the WebKit content process

The sf8 offline boot (divisor 10, serviceProfile=idroid, exit 0) reached the tab overview, Safari start page and address keyboard. MobileSafari 190 and GPU 246 passed semaphores to WebContent 244, which successfully signalled them. After accepting two 9,469,952-byte GPU surfaces it hit reason=surface on a 1,676-byte MOVE_SEND to Safari and trapped in JavaScriptCore+0xaec67c.

Stage an additional reference to the original received section for the lifetime of a pending surface send. The guest mapping retains its own independent lease. Validate the source, length and bridge before staging. The third-task test now receives the relayed surface at the supervisor port and observes writes from both endpoints for both tested pixel formats. Both native port suites and all 55 bridge tests passed.

## 2027-01-01 15:27:08 +08:00 — Account for live IOSurface batches separately from Mach snapshots

In sf9 (serviceProfile=idroid, divisor 8, exit 0), MobileSafari 232 launched and the software keyboard submitted data:,ok. WebContent 273 accepted semaphores from Safari and GPU 274 and two shared surfaces. Its 1,684-byte message with two descriptors returned MACH_SEND_TOO_LARGE and JavaScriptCore trapped at +0xaec688. The address bar changed to data: but the page was blank.

Charge existing live surface references separately from copied payloads. Limit the surface batch and all parked sends together to 32 MiB, while retaining the 16 MiB single-section and ordinary payload limits and the receiver's existing memory-entry quota. Both native port suites passed. For both pixel formats, a four-descriptor overdraw preserves the right and two 1536 by 1536 buffers fit in one message.

## 2027-01-01 15:41:29 +08:00 — Record Lite Safari navigation and the WebContent exception-port failure

Booted 438d844 with the paired bridge on 24C69 at 390x844@3, 192 slots, divisor 8, networking off and a reused private volume. Checked iNT/build/sf10/phase5a.json for serviceProfile=idroid, verified window paint and normal host exit. Manually opened MobileSafari 189, entered data:,ok through the iOS keyboard and pressed Go. Local evidence in iNT/build/sf10 includes start.jpg, data-url.jpg and after-navigation.jpg. The last capture 113 seconds after the input screenshot still shows a blank page with the loading bar. The expected text never appeared. No external site was tested.

WebContent 226 imported semaphores from Safari and GPU 227 and made 51 successful signal calls. Its two-descriptor 1,676-byte send succeeded at workers/226.stderr.log line 7464. Safari accepted both 9,469,952-byte sections in one message and seven surfaces in total. The five Safari and WebKit worker logs contained no rejected rights. Some WebKit sends still timed out. At line 12204 thread_set_exception_ports (3613) returned 46, immediately before the JavaScriptCore+0xaec654 trap recorded at line 12245. Inspect the requested exception mask, behavior, flavor and port state next. The current trace does not distinguish which validation returned unsupported.

## 2027-01-01 15:50:12 +08:00 — Support Mach exception state registration and faulting thread replies

Safari WebContent reached WTF::setExceptionPorts and failed thread_set_exception_ports (3613) with KERN_NOT_SUPPORTED. The new guest reproduced kr=46 on the old host. Following the iDroid exception path, validate state registrations even for an empty mask and leave existing actions untouched for that mask. Track behavior and flavor per exception, deliver mach_exception_raise_state with a send-once reply right, and apply validated replies to the suspended faulting CPU. Preserve protected identity handling.

The x64 build passed both trust_ports runs (including --service-bootstrap) and runtime.Runtime.test_protected_thread_exceptions. Guest coverage includes mixed actions, zero mask, malformed replies and resuming a real memory fault with edited registers.

## 2027-01-01 16:03:02 +08:00 — Record Lite Safari registration success and remaining blank page

Booted 115749e against 24C69 with a reused private volume, 390x844@3, 192 slots and networking off. Checked iNT/build/sf11/phase5a.json for serviceProfile=idroid, bootClockDivisor=8, gpuMode=full (graphics only), verified window paint and clean window-close exit 0. Opened MobileSafari 196, confirmed data:,ok in the address field, pressed Go and later reloaded. Local screenshots data-url.jpg, result.jpg and reload.jpg show the input and both blank results. The page still did not display ok. No online site was tested.

WebContent 227 accepted Safari and GPU semaphores at workers/227.stderr.log lines 5607 and 7934. The mask=0 behavior=80000002 flavor=1 registration now returned kr=0 at line 12065. No Safari or WebKit signal exit was reported. After registration and again on reload, WebContent accepted a 9,977,856-byte surface from GPU 229 (12652, 107225) and MobileSafari accepted it from WebContent (workers/196.stderr.log lines 101045, 117597). Check the pixel contents at the producer and compositor next to distinguish a blank backing store from a presentation failure.

## 2027-01-01 16:13:51 +08:00 — Isolate IOSurface use counts and test page-sized pixel forwarding

Compared the shared state word at +0x18 with iDroid f8799cc5 kernel/iosurface.cpp. The old host failed the new category-1 assertion (build/red.log). Track two 32-bit use counts per task, update the shared pair atomically, ignore unowned decrements and return outstanding uses on final release. A retained mapping tests cleanup across both tasks.

Replayed the sf11 WebKit page dimensions (1170 x 2097, stride 4736) through the Mach surface path for BGRA and w30r. Checked both edges and padding of every row in the forwarded view after producer and receiver release. trust_ports and --service-bootstrap passed, with a repeat taking 6.03 seconds. In sf11, compositor worker 30 accepted the 9977856-byte descriptors at lines 197192 and 219130. The relevant use traps only show category 0, so category isolation alone does not explain the blank page.

## 2027-01-01 16:16:57 +08:00 — Trace shared surface pixel variation on receipt and use

For traced Lite workers, set IUWP_TRACE_SURFACE_PIXELS=1 on the host to compare CPU-visible pixels on Mach receipt and use-count acquisition. Correlate surface-owner and layout across workers. pixel-diff counts active pixels unlike the first pixel, excluding row padding. Zero means uniform, not necessarily white. Locked or GPU-dirty mappings report unavailable. Sampling never requests readback or takes the writer lock, so concurrent writes can affect the result.

Rebuilt the x64 host and ran trust_ports plus --service-bootstrap. Both formats reported the expected 2452321 differences on both descriptors. Tests also cover uniform rows with padding, the last pixel alone, and a locked backing. Repeating --service-bootstrap without the flag took 6.05 seconds and emitted no pixel counts. No new System Mode boot was performed. Synthetic content verifies the measurement and transport only.

## 2027-01-01 16:35:23 +08:00 — Support shared IOSurface attachments and reproduce WebKit GPU request shape offline

Existing Lite logs show WebKit GPU returning 0xe00002c7 on selector 9 with 56 input bytes six times in sf11 and five in sf12. An isolated arm64 program using the stock 24C69 IOSurface client, a 1170 x 2097 w30r backing and a synthetic numeric color-space attachment reproduced this failure and exited 32. The logs do not expose WebKit's key or payload. This isolates an API failure without proving the cause of the blank page.

Following iDroid f8799cc5 kernel/iosurface.cpp, implement selectors 9, 10 and 11 with a shared, bounded dictionary, independent attachment seed, byte size and checked inline or out-of-line reads. Keep private attachments local. Accept self-contained scalar, string and data leaves. Reject nested objects, references and oversized updates without replacing existing values. The stock client exposed an out-of-line dictionary read after the first write succeeded.

The same standalone program now exits 0. Rebuilt the host and surface guest. From the Safari worktree, python -B iNT/tests/firmware.py ../phase5a/apps-24C69 Firmware.test_application_iosurface passed in 0.408 s without a System Mode boot. Both trust_ports runs passed, including --service-bootstrap with cross-task replacement, malformed update rollback and removal. No Safari relaunch or screenshot was used for this fix.

## 2027-01-01 16:39:27 +08:00 — Answer WebContent task VM queries from guest memory accounting

WebContent requested MIG 3405 flavor 22 with 93 words 15 times in sf11 and three in sf12. The isolated taskinfo guest reproduced kr=4 and exited 25 on the previous host. Added self-task VM accounting using mapped guest ranges, resident pages, private backing and remaining budget. Return revision-limited fields at iDroid's 24C69 offsets. Peak fields track observed maxima at query time. Restricted task-name rights are unchanged.

Rebuilt the x64 host. Runtime.test_task_dyld_info now passes with the 38- and 93-word queries and Runtime.test_protected_thread_exceptions passes. No system boot. For the previously reported WebKit send timeouts, all timed-out dba0dba buffer/port/size tuples from sf10 WebContent and the sf11/sf12 Safari and WebKit workers had a later successful send. Preserved queue backpressure.

## 2027-01-01 16:43:38 +08:00 — Implement IOSurface color metadata, detach state and transaction queries

The old standalone ARM64 surface test failed at detach-mode readback (exit 35). Matched the 24C69 client call layouts to selectors 5, 27, 43, 54 and 58. Store the YCbCr matrix and masked bulk fields in the shared status page, update masked detach bits and timestamp in its second block, register CoreVideo's bridged keys and clear them on recycling. Validate the local reference before reporting an empty transaction list, as the runtime has no transaction producer. Use iDroid f8799cc5's bulk field layout and dictionary publication behavior.

Firmware.test_application_iosurface passed in 0.828 seconds against the stock 24C69 frameworks without System Mode. The test checks successful replies for all eight tested attachment and transaction methods. Both trust_ports runs passed, including cross-task metadata, invalid length rollback, masked clearing and stale transaction IDs.

## 2027-01-01 16:46:32 +08:00 — Reserve aligned Mach arenas lazily and implement bounded self-task VM reads

Reproduced WebContent's aligned 2 GiB Mach allocation (flags 0x3f000001) returning kr=3 in an isolated guest. Use the existing sparse anonymous reservation index for large anywhere read/write mappings with demand paging and no backing object. Keep normal alignment, per-page budget checks and fixed mapping rejection. Updated the stale mmap expectation to exercise both valid sparse and invalid fixed requests.

The compositor's self mach_vm_read (4804) returned MIG_BAD_ID. Snapshot readable guest bytes on send, using existing bounded out-of-line receive mapping and queue accounting. Reads are restricted to the guest's own task right and must fit the 4 MiB queue including the reply. Old guest probes exited 9 and 28 respectively. Firmware.test_system_arenas, Firmware.test_application_iosurface, Runtime.test_task_dyld_info and Runtime.test_protected_thread_exceptions all passed offline, including first/last page access, release, independent snapshots and invalid addresses.

## 2027-01-01 16:50:18 +08:00 — Handle guest thread policy, public host and task debug port requests

Reproduced MIG_BAD_ID for thread_policy (guest exit 10) and invalid_argument for HOST_PORT (guest exit 40). Implement guest-local advisory timeshare, round-robin and FIFO policy, extended/precedence setters and readback. Preserve host scheduling. Route arm-io property requests to registry handling with the existing node name and a missing-property result for unknown keys. Support the public local host right and per-task debug control port with normal send-right retention and death cleanup. The host privileged port remains restricted.

Rebuilt the host and guest probes. 13 Runtime tests passed in 1.555 s, including VM, remap, snapshots, ports, thread exception and service cases. Two Firmware tests passed in 0.958 s. Both trust_ports runs passed. No system boot. The sf11 compositor's failed selector 34 lookup preceded the first Safari IPC. Two sf12 lookup failures came after the last Safari surface delivery without enough descriptor identity to associate them. Deliberately preserved missing-object, private-handle and inaccessible-address errors. The previous clock-divisor-4 termination and end-to-end navigation remain unverified.

## 2027-01-01 17:20:05 +08:00 — Preserve IOSurface cache mode and avoid waiting for an absent accelerator

Reproduced a white page on 6ceb554 in sf13. Submitted data:text/html,<h1>hello manually using the guest keyboard. The report confirms idroid, divisor 8, network off, GPU mode full, clean window close, and no WebKit or MobileSafari signal exits. WebContent 248 installed exception ports successfully. GPU 250 opened TimesNewRomanBold.ttf and the 9977856-byte sections reached Safari 226 and backboardd 30. The apparent mach_vm_read kr=5 was the upper address word of a successful OOL reply. Log that reply correctly.

Match iDroid's IOSurface cache mode at offset 0x64 and retain it in the shared layout. For a fixed display without an accelerator, use the existing unsupported enumeration result even without a scanout callback. This removes a 30 guest second QuartzCore retry in the isolated ARM64 CGIOSurfaceContext probe. The 1170 x 2097 w30r context still failed the red fill check with six bitmap variants, while the two BGRA controls passed. Both native trust_ports runs, 13 Runtime tests and 2 Firmware tests passed. This does not establish an end-to-end fix.

## 2027-01-01 17:42:21 +08:00 — Report the SDR panel gamut and exercise CoreGraphics page drawing offline

sf14 verified serviceProfile idroid and clean window close at divisor 8. Worker 21 terminated the first launch (185) with reason 0x8badf00d. Retried via the dock, reloaded and submitted data:text/html,<h1>hello in 228. WebContent 247 reached MIG 3613, GPU 249 opened TimesNewRomanBold.ttf and the compositor received both page surfaces. The page stayed white. The Metal trace had no page attachment attempt in 249. The successful 43- and 50-byte VM reads now log kr=0.

MobileGestalt reads artwork-display-gamut and recognizes P3 and Rec2020 for extended color. Report the virtual SDR output's sRGB gamut instead of advertising the original hardware's P3 support. Keep explicit wide surface allocations available. Add an offline 24C69 CGIOSurfaceContext test to the existing surface guest. An opaque BGRA page must accept a red fill through the real renderer and read back correctly across all padded rows. Both trust_ports runs, 13 Runtime checks and two Firmware tests including the new drawing case passed. Safari format selection still needs a new system run.

## 2027-01-01 18:14:22 +08:00 — Keep IOSurface identifiers stable across boot workers

sf15 at 3fc7403 confirmed idroid, divisor 8, network off and clean shutdown without a Safari or WebKit signal exit. GPU 233 selected BGRA at 1170 x 2097, now attaching and drawing successfully. MobileSafari 201 submitted both 9977856-byte sections to backboardd. The local hello heading was invisible. Adding a red body produced the correct background, and tapping the invisible 20-row textarea focused it and opened the form keyboard. The page was laid out, but its content layer was missing.

Compared with the shared next_id in iDroid f8799cc5. Preserve IOSurface identity across tasks using the host-only boot mapping and a saturating atomic counter. Derive the registry and trace IDs from the session ID. Keep imports gated on the received section and local references. Standalone stores retain their private numbering. Added a receiver allocation before import to verify distinct local creations, rejected guessed IDs and identical imported IDs for BGRA and w30r. Both native suites and all 15 offline checks passed. The effect on Safari requires a fresh boot.

## 2027-01-01 18:48:52 +08:00 — Synchronize IOSurface backing at Mach port publication

Both sf16 (GPU compositor) and sf17 (apps GPU policy, CPU compositor) used serviceProfile idroid, divisor 8 and network off. Both closed cleanly. Same red HTML background without a visible heading or form. sf17 backboardd accepted the page and retained a surface without taking an explicit read lock on it.

Reproduced stale backing data offline in system_gpu_panel. After a resident write, the shared CPU mapping still held the previous half-alpha sRGB color (0,137,187,128) at publication. The test failed at line 734. Separate port export from ordinary sharing. Synchronize dirty GPU data to the section under its lock before handing out the port. Publish CPU writes to the GPU if a local writer keeps its lock, as in iDroid's selector 35. Preserve the live GPU resource and lock lifetime. Rebuilt system_gpu_panel now passes on D3D12 including the previously failing read and the retained writer case. Both trust_ports runs, 13 Runtime tests and 2 Firmware tests passed. Retest the page separately.

## 2027-01-01 19:03:27 +08:00 — Record Lite Safari content layer verification after surface publication

Retested 3158c8e in sf18 with --service-profile idroid --boot-mode reuse-data --boot-clock-divisor 8 --network off --display 390x844@3. The report confirms serviceProfile idroid, GPU mode full, clean window close, exit 0 and no MobileSafari or WebKit signal exits. Opened MobileSafari 196, reloaded, expanded the address and pressed Go. Local evidence in iNT/build/sf18/go.jpg and result.jpg shows the red page without its hello heading or textarea. Earlier sf15/form-url.jpg and sf15/keyboard.jpg show the same test and focus response. No screenshots or guest data were added to Git.

Worker 225 completed MIG 3613 and GPU 228 opened the bold font. Worker 196 received the page at line 124160. Worker 30 accepted two 9977856-byte descriptors at line 251170, returned success for selector 34 and incremented use for ID 0x434 at line 251176. There were 126 further resident draws and no new texture attachments or explicit read locks on 0x434. These calls cannot rule out cached views or direct reads. No selector 35 errors were logged. The home dock had repeated outlines during startup. Its relation to synchronization is unconfirmed. End-to-end rendering remains unresolved. The next missing evidence is the compositor layer visibility and sampled texture identity for this transaction.

## 2027-01-01 19:41:06 +08:00 — Merge Safari IPC and surface changes for WSUAP v0.1.5

Merge fix/phase5a-safari-navigation at a9441f1 into main, retaining the Windows packaging work and both branches' test records. Only this log required conflict resolution. Use the tested main snapshot as the gate for tagging the same commit for Windows x64. Safari remains experimental in iDroid Lite. The local HTML background appeared in sf18 while the heading and text area stayed invisible. Include that limitation in the release notes.

## 2027-01-01 22:01:59 UTC+08:00 · Phase 5B Unity startup and display link delivery

Reproduced a pre-frame read fault twice with Subway Surf 3.73.1 build 99333 on main 8f14ee2. Unity requested UIDevice.identifierForVendor and passed a missing UTF-8 string to strlen after the LaunchServices identifier lookup failed. Preserve a successful UIKit result and otherwise persist a randomly generated NSUUID inside the isolated app home. This gives per-install stability without cross-app tracking or host identity. The emulator still reports invalid memory accesses normally.

The next blockers were pthread creation returning EAGAIN while managed workers started, and a runtime-created app delegate class with no image being rejected as a display link target. Raised the bounded ordinary pthread pool to 128 while retaining the separate workqueue and policy checks. Classify dynamic subclasses by the nearest image-backed superclass and validate the method on the actual receiver. Permit unprotected class D creation in a private home subject to existing mode and path restrictions. This removed repeated protected-open failures during binary image logging. Added scalar and vector Metal math overloads for log2, reciprocal square root, sine and fractional part.

The offline game reached age selection and presented via D3D12 at 390×844. Confirmed local ID persistence across launches. Loading included a 129 second frame interval. The live runs started before the final sine and fractional-part additions. Some shader variants requested texturecube or derivatives, which remain unsupported. Tests passed for the file sandbox, 15 GPU cases and 9 firmware cases covering dynamic display links, foreground identity, concurrent pthreads, scheduling and scrolling. The IPA suite passed 44 cases and skipped 4.

## 2027-01-01 22:14:00 UTC+08:00 · One rolling Latest snapshot

- Reuse the existing GitHub release ID and change its versioned tag and assets after a successful main build. Keep old Git tags for comparisons and launcher compatibility. Stable releases explicitly opt out of Latest.
- Ordered rolling snapshots by the current ZIP upload time because editing a release preserves the original publication date. Checked the live comparison starts at v0.1.5 and simulated replacement and stable commands offline.
- Marked snapshot-0.1.4.30 Latest and removed the superseded .29 release. The current snapshot predates v0.1.5 until the next successful main publication.

## 2027-01-01 22:45:41 UTC+08:00 — Connect WSUAP to the WSM WinUI launcher

- Added a macOS page before iOS setup, with English and Simplified Chinese resources, trusted installation selection, instance listing, creation from ready firmware, import, and native show/edit commands. Refresh the library on return and restore the prior iOS page.
- Use WSM's own store protocol and leave firmware preparation, guest sessions and data volumes with WSM. Keep its dependencies separate from the older CLI. Added an optional build and staging script and documented the Windows 11 x64 requirements.
- Built WSUAP without warnings and built teamCreating/wsm b054a4d locally. Staged its full runtime in build/WSM and passed all 21 upstream store tests. Ran launcher/test.ps1 -ExpectUpdate -WsmDirectory ./build/WSM -Sysroot .local/phase5a/apps-24C69. Verified an empty library, a Unicode fixture, native instance selection, return to iOS, update deferral, storage, logos, capabilities, mode settings and app library. No guest boot or real firmware installation was performed.

## 2027-01-01 23:07:46 +08:00 — x64 ARM64 NEON floating-point translation

Gameplay samples included vector-heavy Unity code. Lower FP32 vector FADD, FSUB and FMUL to one vector helper per instruction. Use SSE for four bounded lanes when the guest already has sticky inexact, both rounding modes are nearest-even and host exceptions are masked. Other cases use the existing per-lane SoftFloat operations. Keep this change in the x64 Unicorn build and include the patch in its cache signature.

Built the x64 runtime and passed 1,200 scalar equivalence cases including flags, aliasing, special values and upper-lane clearing. Eight existing Unicorn regression programs passed. A local loop of six million vector instructions took roughly 31 ms versus 65 ms previously. Stopped Subway Surf during loading at the user's request. Gameplay FPS and the 60 FPS target remain unverified.

## 2027-01-01 23:10:11 +08:00 — Phase 5B application startup and scene actions

Installed four unencrypted ARM64 packages in an isolated library on 24C69. Musiver 2.0.2 repeatedly trapped at libxpc +0x1b034. A FrontBoard transition carried a nested XPC send-once value and a matching Mach descriptor. Validate descriptor ownership, counts and the nested payload before dispatch, then release unused completion rights with the standard send-once notification. Do not claim an orientation change on a fixed display.

The original 1,224-byte transition now gets a reply. Musiver migrated its databases and then reported a separate SecItem parameter error. The xpcwire, scene and trust_ports executables passed. With client networking, LangEasyLexis 5.11.14 opened the book catalog and X 12.55 reached notification setup. Subway Surf 3.73.1 presented Metal loading frames and was closed at the user's request.

## 2027-01-01 23:14:28 +08:00 — Generic password queries in Application Mode

Musiver supplied an opaque credential context with an ordinary password lookup. Accept the context as query metadata and preserve supported accessibility classes on process-local items. No shared groups, persistent secrets or device authentication are granted. Added tests for lookup, insertion, attributes, class matching and unsupported policies. The trust_ports test passed. Musiver completed the read and insert sequence and then reached a separate failure registering a classic kqueue event.

## 2027-01-01 23:15:51 +08:00 — ARM64 NEON two-lane FP32 on x64

Static review found that .2S FADD, FSUB and FMUL always used the lane loop. Select separate helpers at translation time. Read and write only the low 64 bits, clear the destination tail and keep the original rounding, sticky flag, input range and SoftFloat checks. Rejected a runtime width branch after a pinned trial slowed .4S by 11%. Extended the scalar oracle to 4,704 cases including inactive signaling NaNs, range boundaries and flush-to-zero. All passed.

Compared with the previous four-lane-only fast path on one logical CPU (affinity mask 64). Each process ran four loops of two million FADD/FSUB/FMUL triplets on ordinary values with inexact set. Discarded the first loop and used the median of three. Randomized order within 30 pairs (seed 40481). For .2S, medians were 62.39 and 43.56 ms, with a median paired reduction of 30.56%. All 30 pairs improved (one-sided exact sign test p = 9.31e-10, alpha = 0.05). No significant .4S speedup (16/30). In another 60 randomized .4S pairs (seed 782332), 53 ratios were below the 1.05 slowdown threshold (one-sided p = 3.84e-10), median paired slowdown 0.46%. This measures the instruction loop only. No game was started.

## 2027-01-01 23:20:01 +08:00 — Classic kqueue registration receipts

Musiver's background runtime duplicated a kqueue and submitted a wakeup registration with the same input and output buffer. The host rejected EV_RECEIPT with ENOTSUP. Return per-change EV_ERROR receipts for both event layouts without collecting pending readiness, preserve the caller's udata and stop at output capacity. Test mixed success and failure, in-place buffers, deferred user readiness and wide deletion.

The updated kqread test and the kqvnode guest passed. The network suite passed 16 tests with 8 skipped without a system root. Musiver logged build.complete and initialized its server manager. The next issue was an entrance animation stuck at low opacity.

## 2027-01-01 23:26:55 +08:00 — x64 ARM64 vector comparisons, table lookup, Q transfers and fused arithmetic

Batch FP32 FCMEQ, FCMGE and FCMGT for .2S and .4S. Use SSSE3 shuffles with explicit high-nibble masks for TBL and TBX, including multi-register wraparound. Dispatch ordinary FP32 FMLA and FMLS to hardware FMA only when AVX state is enabled and rounding, sticky flags and operand bounds permit it. Preserve scalar paths for exceptional values and unsupported host features. Reuse paired memory checks for each 128-bit Q transfer in LDR, STR, LDP and STP, preserving two ordered 64-bit accesses on misses. Reload the high lane after a first-word MMIO callback.

Linked the x64 host. The new vector test passed with paired memory enabled and disabled, including scalar result and FPSR comparisons, forced feature fallbacks, all byte indices, overlapping register tables, MMIO mutation, page crossings and restart on 4 KiB and 16 KiB pages. Ten existing x64 Unicorn probes passed (neon_f32, budget, pair_load, pair_store, compare, indirect, shared_tlb, svc, svc_result, store_exit).

Local instruction microbenchmarks compared the previous two-lane build with this one. Each pinned run executed one million triplets. Two ABBA blocks yielded 16 samples per build after warmup. Median thread cycles fell 61.0% for FP32 comparison, 54.1% for single-register TBL/TBX, 33.2% for Q stores and loads, and 75.8% for fused arithmetic. These figures depend on the CPU and input mix. No game was launched.

## 2027-01-01 23:28:07 +08:00 — SwiftUI animation, Metal queue support and frame pacing

- The SwiftUI view graph uses its own display link. Schedule that framework class on the existing main-loop clock, with the same callback signature checks as application links. Musiver reached the fully visible Add Server page with IUWP_METAL=0. Expose the queue properties and unsupported Apple pipeline-cache responses used by QuartzCore in Application Mode. This cleared a missing selector and a Metal loader assertion. Accelerated Musiver still stalled after an IOSurface notification error.
- Use the existing reduced preview on the initial tap refresh when the last full paint exceeded 100 ms. Keep a full-resolution follow-up. For scripted waits, include painting in the capture interval. In one 390x844 TapLamp run per build, first-to-fifth composition starts were 2.930 s before and 2.077 s after, with identical BMP hashes. This measures scripted cadence only. X took 4.63 s from pointer release to the next preview and 16.56 s to settle during a login transition.
- X reached the username form without credentials. LangEasyLexis reached the first quiz in guest mode after downloading a book. Local shortcuts use client networking and the isolated test library. X and Musiver use software rendering. No accounts or external music servers were configured.
- The IPA suite passed 44 tests with 4 skipped. All 15 GPU tests passed. Six firmware display, scroll and window tests passed after updating TapLamp to recognize a matched notifyd lifecycle on complete system roots while rejecting unrelated diagnostics. The keychain remains process-local and real-time performance is still limited.

## 2027-01-01 23:31:49 +08:00 — Follow SwiftUI's scheduled display run loop

Musiver could still stop partway through its welcome animation on relaunch. Schedule and remove the view graph timer on the loop supplied to the display link, including the dedicated rendering loop. Keep other application and scroll callbacks restricted to the main loop and make the background flag atomic. Rebuilt the bridge and passed the two display link tests, paging and TapLamp.

Verified all three local shortcuts. X reopened its login options and LangEasyLexis retained the guest plan. Musiver showed the complete welcome screen with software rendering. Two Add Server attempts did not expose a configuration form. Server setup, music playback and persistent credentials remain unverified.

## 2027-01-02 00:43:37 +08:00 — Accelerate widening NEON image operations and skip expired transition previews

Phase 5B Application Mode sampling showed vImage spending substantial time in byte expansion and halfword multiply-accumulate loops. Use SSE2 for UXTL and widening signed/unsigned 16-bit multiplies on x64, reading overlapping inputs before writing. When a slow preview exhausts the motion interval, schedule the full model immediately. A profiled 390x844 Musiver welcome tap took 9.04 s from release to settled versus 12.68 s previously (one sample per build, still slow, no page change). The x64 vector fixture and six UIKit firmware tests passed.

## 2027-01-02 00:56:16 +08:00 — P1 timer polling, TLB refill conflicts and Mach receive

Reviewed main 3ea7fca and the scheduling, prewarm, budget, paired-memory and JIT experiment records. Main already defers snapshots and scopes TLB invalidation. The request-priority experiment 0209962 measured 23.020 s versus 20.339 s at its boot marker. Kept its policy separate and made no System Mode runs.

Cache the earliest armed Mach tick, invalidating it on cancellation, rearm or destruction. Recompute the minimum during expiration and still evaluate shared and service deadlines independently. Resolve the receive port once on the local path and revalidate after shared polling. Hold up to 64 displaced live map nodes for conflicting pageProtection lookups. Invalidate both slots before erase and read permissions from the node. Kept the original single lookup for ordinary syscall copies after exploratory variants gave mixed results. Corrected the test addresses to conflict under the folded page hash.

Built the x64 host and passed trust_ports and native_memory. Compared identical fixtures against the original headers with --bench-receive and --bench-copies. Used thread cycles per 100,000 calls, 12 blocks alternating logical CPUs 2 and 6, randomized ABBA or BAAB order, and interleaved identical-binary A/A controls. Background programs continued running. Median paired reductions and 90th percentile absolute A/A differences were 89.03% and 2.31% for 64 future timers, 88.25% and 7.07% for two conflicting refill lookups, and 29.13% and 6.29% for empty local receives. All three improved in every block. Ordinary copy controls changed by 0.19–2.17%, within their 4.61–10.73% A/A variation. The earlier 5.5% getrlimit slowdown was inconclusive. These are isolated workloads, with no application FPS or boot-time claim.

## 2027-01-02 01:05:44 +08:00 — Route hosted gestures through UIKit hit contexts and refresh settled SwiftUI views

Phase 5B Application Mode. A plain view hit selected the host but missed the SwiftUI responder. Use the available UIKit hit context in window coordinates before collecting gesture recognizers, preserving the original UIView. Local coordinates missed targets inside offset list cells. Coalesce SwiftUI graph callbacks using a timestamp and allow an earlier idle draw once updates quiet down. No app-specific actions or diagnostic touch logging remain.

Validated Musiver welcome, privacy consent, server list and Navidrome form at 390x844 with software rendering. Cold list selection to first submission took 40.30 s, including 39.44 s before composition while X was also running. This remains slow. No server or credentials submitted. Ten firmware checks passed. Validate matched notifyd start/exit records separately and verify the four evenly spaced moves generated by PointerQueue::swipe. IPA suite passed 44 with 4 skips.

## 2027-01-02 01:08:02 UTC+08:00 — Migrate WSUAP to the WSM C++/WinRT launcher layout

- Replaced the separate macOS launcher integration with a native WSUAP executable. Adapted the WSM b054a4d title bar, NavigationView, responsive welcome artwork, action cards and history. Included its MIT notice. The native window owns layout, activation and page selection.
- Keep IPSW and IPA operations, system profiles, progress, storage, capabilities, logos, developer controls, diagnostics and updates in process. Reuse the existing WinUI XAML and managed feature code through the .NET 10 host. No external WSM installation is required. Stage the same native entry point for portable and MSIX builds.
- Built with launcher/build.ps1. Verified first run, navigation, back history, both configured home actions, update deferral, storage cleanup, logos, device scan, developer-only Full and Lite defaults, and TapLamp IPA progress, update and removal with the isolated WinUI test. Support, storage, developer and updater tests passed, including damaged archive rejection, restart and locked-file rollback. No fresh IPSW download, guest boot, signed MSIX installation or release was performed.

## 2027-01-02 01:08:22 +08:00 — Evaluate a dedicated AArch64 recompiler for iOS on Windows x64

Kept the runtime unchanged. Added [the study](docs/ios-arm64-backend.md), a freestanding ARM64 guest, a paired benchmark runner, timings and callback counts. Fixed the offline comparison to check the existing Unicorn deadline diagnostic separately from the probe's budget diagnostic. Both hosts must still stop a no-syscall loop with exit 125.

Built isolated hosts from 3ea7fca using the prepared native archives, rebuilt the Rust and UIKit bridges and tried a 37-bit page table only in an experimental copy. The iOS main stack lies above the original 32 GiB inline lookup range. Widening cut the stack loop from 44.05 to 3.45 ms but left frequent authentication-related exits and read-only callbacks. On Core Ultra 5 225H, Windows 11 Pro build 26300, the six balanced application orders gave TapLamp medians of 4.76 s for Unicorn, 11.21 s for the original Dynarmic probe and 10.15 s with wider coverage. All 34 measured TapLamp launches across the three series matched the callback and final RGB checks. Keep Unicorn as the default and measure hot-block and ARM64e improvements independently.

Both table widths passed all 10 Rust tests. The offline comparison passed including instruction and time limits, authenticated calls and FP16. Verified the final benchmark guest and all six orders in a 198-row kernel smoke run. Checked the study tables and timing series against the raw measurements. Reanalyzed an earlier application frame trace separately. No new game, System Mode boot or Windows 10 run was performed.

## 2027-01-02 01:48:54 +08:00 — Measure the WSM Dynarmic fork on the iOS application host

Pinned yushu789/dynarmic f731984 from the vendor gitlink in teamCreating/wsm b054a4d. Added separate -WsmFork and -JitAuth builds to isolate the revision change from calling the iOS signer within translated blocks. Preserved the iNT authenticated load handler, budget checks and the default backends. The fork needs its own biased state offsets and templated CAS fallback in the probe patches. The original offsets failed two atomic tests before correction.

Reran the original three hosts and three fork variants in a balanced six-host schedule. The [comparison](docs/ios-arm64-backend.md) covers 864 timings and six independent diagnostic launches. On TapLamp the 35-bit revision change saved 18.2%, direct callbacks saved another 35.2%, and covering the main stack saved another 13.7%. The best fork still needed 22.1% more time than Unicorn. Retain the fork as an experiment and measure read-only page handling next.

Validated the 78 medians, 12 application contrasts, order balance, callback totals and identical RGB hashes. The original probe and fork passed 10 Rust tests each. The callback build also passed a new failure-path test. Both fresh fork builds passed offline comparisons and Application Mode library, threading and TapLamp checks. Timed runs used the earlier isolated 3ea7fca fixtures on Windows 11 x64. No game, Windows 10 run or System Mode boot was included.

## 2027-01-02 02:12:11 +08:00 — P2 linked A64 register forwarding and isolated workers

Reviewed 5e7345a, the Dynarmic comparisons and the CPU register, dispatch and budget experiments. The self-select trial 004827b regressed by 188.26% with unpredictable input. Kept the default backend and avoided an additional data-dependent guest branch. Added a separate x64 Unicorn archive option and an offline probe under iNT/tools/experiments/p2. The candidate retains canonical GPR writeback, skips a matching entry reload on direct links only and reloads after slow polls. It verified 15 links in a 16-block chain.

Both archives passed synthetic checks including callback mutation, stop/resume, code replacement, register width, flags, isolated guest writes and 128 shared-page mailbox handoffs per workload. Eleven existing x64 Unicorn tests passed on the candidate. No game, app or System Mode launch. The two-worker fixture uses separate warmed CPUs and explicit host phase synchronization. Shared guest exclusive reservations, simultaneous conflicting writes, IPC and process-wide invalidation remain outside the fixture.

Two 12-group runs per CPU pair alternated serial and parallel execution with randomized A/A and A/B groups. See the experiment README for paired medians and background noise. Mixed-chain CPU cycles fell 7.69% and 6.43% (47/48 groups faster). Short chains had no clear gain. Isolated jobs reached 1.87–1.94x parallel speedup across both builds. Serial wall time changes stayed within A/A variation. No production switch was enabled.

## 2027-01-02 09:03:43 +08:00 — P2 shared-page scheduling experiment

Extended the isolated dual-engine probe on 63ee4cd. Serialized memory slices because a non-parallel Unicorn translation can split an atomic operation across host accesses. Added page generation checks for exclusive reservations and protected code replacement across engines. Reproduced execution beyond a changed stop PC with a cached block and retired the fixture page when the boundary changes.

Compiled both probes against the existing baseline and forwarding archives. Both passed the original checks and the new contention, restored-value, fault recovery, boundary and code publication checks. Ran 12 randomized A/A and A/B groups per archive, CPU pair and shared-read interval. Median wall time reductions ranged from 42.63% to 49.29% across eight configurations. A/A absolute P90 reached 15.60%. See the P2 README for individual results. The test isolates compute-heavy slices and leaves production scheduling unchanged. No app was launched.

## 2027-01-02 09:12:50 +08:00 — P2 memory locks, translation boundaries and thread handoff

Reviewed main e0a5994, the earlier shared-TB and service scheduling experiments, the pinned Unicorn exit cleanup, and the iOS Engine resume and synchronization paths. Kept the changes under iNT/tools/experiments/p2. Recognized bounded memory slices take a page reader lock and one 64-byte stripe, with page-exclusive fallback for unknown or spanning accesses. Per-stripe write generations protect exclusive reservations. Targeted invalidation kept all 15 interior translations on a chain revisit. The whole-page control regenerated 15.

Added deterministic overlap, contention, host copy, spanning write, context restore and migration, duplicate claim, recovery callback and code boundary checks. Used the existing baseline and register-forwarding archives to isolate the tests from concurrent production work. Both original probes passed. The final shared suite passed five repeats on each build and CPU pair (20 runs). Two measurement rounds covered 384 A/B groups and 384 A/A controls. The P2 README lists paired wall reductions and control variation. Same-address reads improved 47.34–48.26%, disjoint stores 46.44–49.99% and the multi-block boundary test 37.28–40.73%. The adjacent single-block case remained within noise.

No application or service was launched. The live scheduler is unchanged. The recovery callback is a stand-in. Actual VM aliases, host writers, IPC, queue ownership, budget preemption and progress for split unsupported exclusive sequences still require integration checks.

## 2027-01-02 09:29:14 +08:00 — Phase 5B Application Mode page transitions and repeated input

The software renderer had no per-frame CPU attribution. IUWP_PROFILE_FRAMES=all now includes software submissions and preserves the Metal-only setting of 1. The inspector parsed nine consecutive intervals in the local Musiver recording. Frame samples identified a large amount of Swift runtime execution before composition. The long-trap trace also showed repeated Windows file walks. Reuse the validated application home directory handles for interactive windows, while reopening mutable descendants and dropping the roots on remount. Native tests cover replacement, rename and unpinning.

Measure the motion budget from dispatch of a key or touch release. If UIKit already spent that interval handling the action or laying out the page, submit the full model directly. Avoid an immediate duplicate if that paint also consumed the interval. Keep graph notifications and idle refreshes. Drain at most eight consecutive backspaces in one turn, calling UIKit for each and keeping the first different event in order. A window test checks every edit across the batch boundary. Rejected a larger pointer cache and changes to affinity or animation settings after local trials.

At 390x844, with X open, the Musiver Navidrome selection took 20.00 s from release to a complete form, including 19.63 s before composition. The earlier observation with X open was 40.30 s. Other host activity differed. In separate solo runs, first and repeat selections measured 22.51 / 18.18 s before and 18.91 / 10.44 s after. Going back took 7.10 s. These are individual observations on a shared machine. They do not establish a stable speedup. X showed a spinner after 3.22 s and the username page after 10.01 s. Entered and removed test text without submitting it. No music server, login or playback was tested.

On LangEasyLexis the isolated client window changed from the home screen to the first question at 33.4 s, back at 5.0 s, and to the same question again at 6.16 s. Polling was every 350 ms plus capture time. The first dispatch alone took 24.0 s. No answers were submitted. These timings still fall short of interactive performance. The first and repeat cases should be measured separately.

The typing fixture initially waited for exactly two idle frames, which a late full model no longer guarantees. Wait for a settled trace event and assert the actual edit sequence. Native memory and the focused home test passed. The IPA suite passed 44 tests with 4 skipped. The final bridge passed the three targeted lifecycle tests and ten firmware checks. The simple queued-tap fixture measured a 24.1 ms median and 31.0 ms p95 from dequeue to submission. It does not represent a real app transition.

## 2027-01-02 10:21:50 +08:00 — P2 iOS scheduler pre-integration checks

Reviewed main 480fd14 and the previous P2 gate. Added a standalone C++ unit test that compiles the actual iOS Unicorn scheduler with private access enabled only for this test. Checked budget overflow before block execution, exact resume and rotation, thread suspension, Mach semaphore wake and expiry, pending syscall register state and the real restart PC callback. The same-owner and switched-owner controls use two views of one guest page.

In the two-worker experiment, made aliases share write generations. Mapping changes quiesce readers, invalidate translations in the virtual TLB and reject stale host copies. Preserved exclusive state across complex cuts with generation snapshots. Tested subword and pair contention, three split points, 128 guest-controlled retries with 256 committed increments, and budgeted exit from a spinning fallback. The production scheduler is unchanged.

Ran iNT/tools/experiments/p2/run.ps1 against both archives. On logical CPU pairs 2/6 and 4/8, each archive passed ten additional scheduler runs and ten shared runs per pair, 80/80 total. Used state and operation counts to avoid mistaking background jitter for an improvement. The compiler reported existing imeCaret initializer warnings in mig.hpp. No applications, firmware or system services were launched. The tests cover a bounded alias model and the real serial scheduler separately. Concurrent live callbacks, arbitrary VM layouts and fairness under arbitrary contention remain unverified.

## 2027-01-02 14:25:20 UTC+08:00 — Complete the C++/WinRT launcher migration

- Replaced the .NET host, C# project, views and runtime services with a native MSBuild project, compiled WinUI XAML templates and C++/WinRT controllers. Adapted the WSM b054a4d project bootstrap and kept its MIT notice. The launcher no longer starts a CLR. Existing external Python and PowerShell tools still perform the iOS runtime tasks.
- Ported profile migration, developer settings and launch plans, firmware resume and SHA-256 validation, IPA workflows, capability probes, storage inventory and guarded cleanup, logging and issue drafts, GitHub update selection, ZIP staging and restart coordination. Kept old data paths and configuration keys. Documented the first upgrade from managed releases.
- Switched CI, ZIP and MSIX packaging to the same native executable. Pinned the miniz and nlohmann/json downloads by digest. Replaced managed test harnesses with native service checks and verified the UI process loaded WinUI without CLR, hostfxr or hostpolicy.
- Built the native launcher, ran native checks, UI automation with the TapLamp IPA and isolated 24C69 app sysroot, and update tests for damaged packages, launcher replacement, rollback and full replacement. A flyout lost focus when the restart and UI tests ran together. Both passed in separate runs. Built ZIP and unsigned MSIX locally, checked both file lists, verified and staged the real ZIP, and tested the extracted launcher. Build Tools emitted two CS1668 warnings for missing optional library search paths. No IPSW download, guest boot, MSIX installation or manual release was performed.

## 2027-01-02 14:26:13 +08:00 — Enable x64 iOS execution optimizations

Enabled register forwarding by default in x64 production builds alongside paired loads and stores. Kept the opt-out and explicit baseline archive. Added application lookahead on a lazy second Unicorn CPU. Only bounded counted loops with integer operations and at most one fixed, aligned private data access qualify. The worker owns disposable scratch mappings. The live scheduler checks thread state, input values, code, permissions, synchronization, instruction budget and polling budget before accepting a completed result. It never waits for a late job. The IUWP_CPU_LOOKAHEAD environment setting accepts 0 to disable the path. Timing diagnostics report offered and accepted counts and committed instructions.

The parallel writer fixture remains isolated. Live shared views, IPC, exclusive instructions and other unverified slices continue on the process owner. System Mode, guest tracing, PC profiling, startup recording and registration skip application lookahead. No launcher installation or download was changed by this work.

Built iNT/build/iuwp.exe with the default build. The production archive reported paired loads, paired stores and forwarding. The link probe reported 15 installed edges. Twelve standalone C regressions, launchd and the expanded scheduler test passed against that archive. The two P2 builds passed the full suite and 80 additional scheduler/shared runs on CPU pairs 2/6 and 4/8. Existing imeCaret initializer warnings remain. No game was launched. The tests establish acceptance and rejection behavior, without measuring real hit rate or FPS under background contention.

## 2027-01-02 14:41:07 UTC+08:00 — WinUI 3 iOS session windows

Launcher sessions open a dedicated C++/WinRT window with a WinUI TitleBar and localized drop-down menu. The launcher supplies its own executable path to the desktop runtime. The existing iUWP renderer creates a child window in that frame so DirectComposition, IME and document input stay on their original thread. Standalone CLI sessions retain the independent desktop window. Activation, reuse, rotation, minimized state, focus, icons and shutdown now account for the outer frame.

Adapted the iPhone Mirroring shortcuts to Ctrl on Windows. The four system gestures use the guarded, clock-scaled digitizer queue, with a hold before release for the app switcher. The system menu also exposes swipe up and the side button. Both modes have zoom, default and standard sizes and the performance overlay. Added gesture tests and an optional -TestGuestWindow UI Automation check to the launcher suite.

Built the x64 launcher and iuwp.exe. Pointer and desktop input tests passed. The isolated launcher suite passed including TapLamp launch, renderer discovery, menu zoom and shutdown. A separate TapLamp run confirmed keyboard reset and second-launch reuse. A short Lite window session (build/guest-lite-1/phase5a.json, serviceProfile idroid) exposed all eleven commands, returned focus to the renderer, accepted Ctrl+0 and exited on window close. This tested the host before reaching SpringBoard. The individual iOS gesture outcomes on a running Home Screen remain unverified.

## 2027-01-02 14:44:20 +08:00 — P2 parallel ARM64 dispatch and shared writable application pages

Integrated bounded batches in the x64 iOS application scheduler on main. The scheduling owner chooses distinct ready guest threads, restores full Unicorn contexts on demand-created CPUs and stages one common working set of resident guest pages. Memory blocks synchronize by stripe for isolated aligned scalar accesses and by a batch writer lock for more complex accesses. Workers share writable bytes during execution. The owner commits changed 64-byte lines and contexts only after every participant finishes successfully. The process and polling budgets are shared. A ready peer's executed instructions are debited from its next quantum.

The worker pool follows runnable demand within the affinity mask and an eight-CPU maximum. IUWP_CPU_EXECUTORS can reduce that limit. Long idle waits release the pool. Rejected batches return to the earlier lookahead or serial path. External mappings, faults, barriers, atomics, traps, pending replies and individually CPU-budgeted work remain owner-controlled. System Mode was untouched. The experiment README describes the eligibility rules and profiling counters.

Built iNT/build/iuwp.exe and ran the P2 default correctness suite. Both archives passed ten additional runs each of the scheduler and shared-memory tests on each logical CPU pair 2/6 and 4/8 (80/80). The production archive passed ten further scheduler runs. Four workers rendezvoused inside disjoint stripe locks. Eight guests with different loop counts produced exact shared sums, PCs, NEON state and instruction charges across four rounds. Also checked partial fault rollback, code replacement, cross-page STP, suspension, pending results, growth, contraction and idle release. Existing imeCaret initializer warnings remain. Used state and count assertions rather than wall-time thresholds under background load. No application, game or service boot was run. Real batch hit rate, frame time, speedup and memory staging cost are unmeasured.

## 2027-01-02 15:11:31 +08:00 — WinUI application composition, RenderBox resources and CPU scheduling

An embedded WinUI surface could remain dark while the application was drawing. Enable a DirectComposition target for that child, including its early bitmap frames. Standalone CLI window defaults are unchanged. Trace the application GPU bridge independently with IUWP_GPU_TRACE.

Musiver stalled after an IOSurface notification error. RenderBox was repeatedly allocating an unsupported RG16Float target, then a Stencil8 target. Support the two formats through the guest and Vulkan bridge, including one-byte stencil rows with a word-sized transfer envelope. Added LA08 private mask layouts and kept BGRA scanout validation separate. A WinUI-hosted Application Mode launch with automatic UIKit, Metal and no forced composition flag reached the full welcome page with a successful draw and completed Metal command buffer. The async notification warning persisted. UIKit still uses software snapshots for final window content.

Back off repeated rejected parallel batches exponentially, bounded at 4096 eligible rotations, and reset after success. Defer construction of the lock array until at least two participants qualify. In one diagnostic run only 1 of 28 attempted batches committed and that batch executed 15 instructions. The scheduler and port fixtures and both GPU format checks passed. Built the x64 host, guest bridges and Vulkan DLL. No page-speed comparison was run.

## 2027-01-02 15:20:12 +08:00 — Prioritize interactive input over redundant UIKit snapshots

Check the queue at 60 Hz in interactive mode while limiting scene and responder inspection to 10 Hz during quiet periods. If input arrives during speculative layout, yield before painting with the same bounded deferral used by wheel input. Scripted runs retain the 30 Hz timer.

Use the window, context, dimensions and QuartzCore commit ID to skip unchanged expensive single-window idle paints. Keep the activation follow-up, explicit input, graph updates and motion on the regular path. Missing counters fall back to drawing and a periodic refresh still covers external surfaces.

Rebuilt the guest bridges. The WinUI 3 launch displayed Musiver's complete welcome screen with the Vulkan bridge and DirectComposition loaded. The ignored local Musiver shortcut now requests the WinUI host and no longer forces software mode. No additional page benchmarks were run.

## 2027-01-02 15:26:03 +08:00 — Retain hot framework translations across ordinary heap mappings

The existing Musiver service trace contains repeated eight-page VM allocations as well as larger buffers. The x64 virtual TLB discarded unrelated entries for any mapping above two pages and for every protection change. Invalidate only the relevant identity RAM entries for aligned data mappings up to a quarter of the active table, capped at 256 guest pages. Apply the same rule to whole-region data protection changes, checking both old and new rights. Retain the full flush for executable transitions, splits, dyld slots, table growth and other unsupported cases.

Built the pinned Unicorn library and x64 host. The shared TLB fixture passed including 128 KiB map, write revocation through plain and tagged aliases, permission restoration, unmap, and unrelated page retention. Relaunched Musiver from the WinUI app library with Metal enabled and diagnostic logging disabled in the isolated local profile. No fresh timing run.

## 2027-01-02 15:32:27 +08:00 — Coalesce contiguous A64 vector memory accesses on x64

Existing Musiver frame samples point to vImage and the system memory-copy loops. Their code includes full Q register LD1/ST1 lists and Q register pairs. Lower these operations to a single full-span TLB tag check and direct unaligned XMM moves when the entire access is ordinary RAM on one page. Keep the original ordered eight-byte memory operations and exit checks on misses. A fault can leave a partially loaded list element, while paired loads publish a complete Q at a time. Keep writeback after the transfer.

Rebuilt the default x64 Unicorn library and installed the host for subsequent launcher starts without closing the live Musiver window. Vector, paired load, paired store and shared TLB fixtures passed. New checks exercise both page sizes, wrapping lists of one through four registers, unrelated Q pair indices, unaligned accesses, final-lane faults, overwritten data and writeback. No page-switch timing run.

## 2027-01-02 15:36:08 +08:00 — Move the x64 scheduling callback off the normal translated path

The normal entry of a translated block previously jumped over a private copy of the polling callback sequence. Emit a fall-through budget and exit guard. Only the rare path materializes the block address and jumps into the shared x64 prologue stub. Restore a forwarded register after the callback and use the original block's continuation for precise guest PC recovery. Keep the self-contained layout for native body publishing and replay. The polling interval and stop conditions are unchanged.

Added a chained block check that edits X0 inside the callback, continues on the translated path and verifies the resumed result, PC and exact budget. The budget, indirect dispatch, shared native code, JIT commitment, vector, store-pair, load-pair and TLB fixtures passed. Rebuilt the WinUI launcher's x64 host for subsequent launches while leaving the active session running.

## 2027-01-02 15:42:30 +08:00 — Wake the Application Mode main run loop on desktop input

A quiet UIKit window previously polled the host for input at the interactive refresh rate. Signal the scheduler on the empty-to-nonempty transition instead. A task-local Mach message wakes the main run loop and advances the existing input timer. Only that timer consumes the queue, preserving touch ownership, keyboard order and tracking modes. Both Windows wait paths recognize the wake. Quiet windows can sleep until the next scene or refresh check, bounded at 100 ms. Keep the existing polling path when subscription is unavailable. The wake does not interrupt a running UIKit action.

Rebuilt the guest libraries and the x64 host. The native input fixture passed including queue edges, malformed requests and unsupported hosts. The isolated SceneLifecycleProbe received the wake and delivered one tap. EditProbe keyboard delivery also passed. Installed the host for the next launch without disturbing the existing session.

## 2027-01-02 15:46:24 +08:00 — Inline widening and lane shuffles in x64 image processing loops

The previously sampled vImage code contains repeated byte expansion, halfword multiply-accumulate and half-register rotations amid the contiguous loads and stores. On x64 hosts with 128-bit TCG vector support, emit these as vector operations in the generated block. Pair the low and signed or unsigned high halfword products and interleave the chosen half to form full 32-bit lanes. Preserve overlap semantics by reading the sources before storing, and use the original helper path without AVX.

Rebuilt Unicorn and the x64 launcher host. Widening checks passed both normally and with the backend's AVX flags disabled. Extraction tests cover distinct registers, in-place rotation and overlap with the second operand. Pair loads, pair stores, the shared TLB and isolated input wake and typing fixtures passed. Installed the new executable without closing the current window. No page benchmarks.

## 2027-01-02 15:52:58 +08:00 — Fuse aligned A64 CAS and LDADD on x64 RAM

Earlier shared-cache samples showed frequent A64 atomic operations in Swift and Objective-C lifetime management. In serialized, uninstrumented little-endian translations, calculate the TLB slot once and validate both aligned read and write tags, then issue LOCK CMPXCHG or XADD directly. Misses preserve the ordered helper accesses, including a write check on failed comparisons, and check for a requested exit before publishing the result. Leave exclusive reservations, parallel TCG, hooks and other widths on their original paths.

Built the patched x64 library and host. The new ARM64 MAX fixture passed for ordinary and shared-cache translations, 4 and 16 KiB pages, W/X aliases, protection, faults and MMIO stop/restart. Eight existing translator fixtures and the isolated scene input and text entry probes passed. Installed the matching host for subsequent launcher sessions without disturbing the running app. No app timings collected.

## 2027-01-02 15:55:23 +08:00 — Remove redundant inline stop checks on narrow A64 stores

The x64 single-owner runner already deferred the exit check for 64-bit RAM stores until a helper could actually request a stop. Apply the same policy when storing an X register's low byte, halfword or word. On a miss, dispatch by the memory operand width so that a small store never touches neighboring bytes. Preserve the ordinary translation for byte-swapped operands and nonlocal exits.

Rebuilt the x64 host and installed it for future launches. Added 4 KiB and 16 KiB page-end, cross-page, protected, unmapped and MMIO checks with post-indexed registers. Store, LSE, vector and shared TLB checks passed.

## 2027-01-02 16:00:17 +08:00 — Shorten x64 address translation after the Darwin TLB grows

Specialize new memory operations once the first busy 16 KiB identity-RAM mode reaches at least 16,384 slots. Keep its allocation stable for the lifetime of that CPU, inline the slot mask and use CPU-relative indexed addressing when the table fits a signed displacement. Continue checking the full tag, alignment, permissions and current page addend. A full flush still invalidates every translation. Other modes, small workloads and native body producers retain dynamic lookup. The specialized mode trades further capacity growth for fewer dependent descriptor reads.

Expanded the identity fixture to grow the table with a guest loop before compiling loads, stores and CAS. Verified both cold and grown modes, conflicting addresses 256 MiB apart, tagged aliases, protection changes, unmapping and remapping. Nine x64 translator fixtures and isolated scene input and typing probes passed. Rebuilt and installed the x64 host for future launches. No user app timing runs.

## 2027-01-02 16:04:52 +08:00 — Replace quadratic RAM allocation searches on Windows x64

The existing application trace includes frequent multi-millisecond anonymous maps. After the first free, Unicorn found each candidate's upper bound by scanning every live block again. Keep neighboring RAM offsets linked independently of the size-ordered host lookup list, preserving best-fit and tie order while reducing the gap search to one pass. Before any free, append after the actual highest offset, even if the newest large block was inserted near the front of the size list. Reject aligned starts beyond the immediate successor. Link only after successful backing allocation and unlink both neighbors at release.

Added a deterministic ARM64 fixture for mixed sizes, changing insertion order, hole reuse, zero initialization, page protection, partial unmapping and surviving neighbors on 4 and 16 KiB engines. It and the TLB, LSE, paired load/store, indirect dispatch, SVC result and vector fixtures passed. Built and installed the next-launch host without restarting user applications.

## 2027-01-02 16:07:19 +08:00 — Build flat guest RAM views in address order

When an iOS data allocation is added or released, the generic topology renderer inserts each live region into a growing array and searches for overlapping ranges. Reuse the pre-commit sorted mapping index during scoped identity-RAM updates. Merge the new region or omit the detached one, validate the live count, ownership, order, bounds and disjoint leaf properties and emit a single array. Keep the original priority renderer on mismatches, nested or non-RAM mappings, snapshots and teardown. Physical dispatch rebuilds and listener notifications still use the normal code.

The mixed-order allocation, tagged TLB, LSE, load/store pair, branch invalidation, SVC and vector fixtures passed. The rebuilt launcher host passed isolated scene input and keyboard delivery. Installed it for new sessions with the current Musiver window left running. No application benchmark was run.

## 2027-01-02 16:10:18 +08:00 — Coalesce unchanged interactive UIKit window stacks

Several existing frame traces contain repeated paints costing 100–500 ms. Include these frames in the idle commit check, with up to four skipped half-second probes. Track every visible window in paint order along with its context, commit, dimensions, scale and screen origin. Multi-window stacks use the shorter bound. Keep the existing bound for very expensive single windows. Activation, input follow-ups, motion, graph updates, missing commits and uncollected list edges still require actual work. Keep scripted snapshots unchanged.

Rebuilt the UIKit bridge. Isolated modal sheet and full-screen presentation and dismissal produced intermediate frames. Input wake, retained-window and typing probes passed. After the scroll-edge guard, the input wake, retained window, live drag and DirectComposition texture scrolling probes passed. These are functional checks, not app performance measurements.

## 2027-01-02 16:14:24 +08:00 — Retain jump targets when releasing ordinary iOS data

The generic unmap path translated the data address as an instruction and cleared two jump-cache groups per guest page. On 16 KiB pages that can discard 8,192 slots for each page of a bitmap or heap allocation. The existing whole-allocation guard already removes all data TLB aliases before unmapping. Under that guard, retire any translated blocks by the live RAM block's physical offset without refilling a fetch entry or clearing unrelated branches. Keep the original unmap for executable memory, splits, cache mappings, snapshots and other engines.

A new indirect-return check failed on the parent when unrelated heap data shared a cache group with code. The same check now records a second direct hit. RAM, alias and protection, LSE, load/store pair, indirect invalidation, SVC and vector checks passed. Rebuilt and installed the next-launch x64 runtime.

## 2027-01-02 16:19:05 +08:00 — Use x64 condition codes for ARM carry and overflow

Generate a pair of carry and overflow outputs from the processor flags after a width-specific compare or add. Subtraction reads the no-borrow condition. Addition preserves the carry flag for immediate increments. Keep the ordinary TCG result and N/Z expressions so propagation and dead-result elimination still apply. Retain the original implementation outside the budgeted x64 path.

The regular x64 build now runs 14,000 CMP and conditional branch checks plus 2,000 ADDS, SUBS, CCMN and CCMP cases with aliased inputs, immediate increments, NZCV reads, ADC and conditional flag consumers. These and eight memory, branch, vector and syscall fixtures passed. Isolated input wake, modal sheet and full-screen transitions, retained windows and keyboard entry passed with the rebuilt runtime. No app timing comparison.

## 2027-01-02 16:27:38 +08:00 — Batch page-local AArch64 stores and pipelined copies on x64

Existing Application Mode samples showed recurring short store and copy loops. Recognize complete self-branches by their instruction semantics and register relationships during normal decoding. Let the x64 host perform the repeated work on plain TLB hits. Bound both sides by the current page and both scheduler counters. Keep the last iteration in the translated body to preserve branch flags, pipeline state, and poll boundaries. Leave overlap, faults, instrumentation and native body publication on their original routes.

Built a standalone host from main plus this change, excluding concurrent worktree edits. The new differential fixture checks 12 cases including exact byte and vector contents, callback counts, register state, page faults and explicit evidence of batching. All 12 CPU fixture executables passed, as did the isolated input wake and keyboard lifecycle fixtures. No user applications were relaunched or timed.

## 2027-01-02 16:30:31 +08:00 — Enable P2 scheduling for iDroid display processes

Verified launchd records the iDroid volume marker in the boot mapping after loading the service policy. Use the validated display role independently of boot priority so small process limits keep the same eligibility. Enable bounded lookahead for the foreground app and SpringBoard and reuse the existing transactional ARM64 thread batches for resident writable RAM within each display process. External views, traps, atomics, registration and instrumented execution retain owner execution.

Share a nonblocking Windows mutex pool per boot UUID. The waiting scheduler offsets one batch lane. A preview costs one additional slot. Cap total widths at eight for foreground applications, four for SpringBoard and two for other verified display services, subject to affinity and executor limits. Halve available permits after two low-idle samples and restore them one at a time after sustained headroom. Retire unused workers and release them before long waits. Publish guest register IDs with native bodies and regenerate the local entry load, poll and link offset during replay.

Built the x64 host on e4e3075 with the existing imeCaret warnings. Fourteen standalone Unicorn regressions passed. The native probe installed 15 links in each mode and replayed all 16 published bodies. Tested inherited Lite admission, small process limits, malformed volume markers, a separate Windows child abandoning a permit, partial and exhausted budgets, shared writes, idle reclamation and injected load hysteresis. Baseline and candidate passed 80/80 scheduler and shared-memory repetitions across logical CPU pairs 2/6 and 4/8. The production archive passed 10/10 additional scheduler repetitions. These checks use counters, registers and memory. No guest boot, game, timing comparison or FPS claim.

## 2027-01-02 16:31:28 +08:00 — Vectorize byte alignment in AArch64 image filters

The AVX translation of 128-bit EXT handled only a half-register shuffle. Keep that form and use the SSSE3-capable VPALIGNR path to extract any other byte window from the two source vectors. Skip the duplicate load for a rotation. Hosts without the required features retain the original lowering.

Checked all 16 offsets with five register overlap patterns in both native and forced fallback configurations. The NEON and bounded RAM loop fixtures passed. A separate isolated modal lifecycle run observed one idle follow-up and an input-settled event while the harness was waiting for a second follow-up. Investigating that event contract separately. No user application benchmarks.

## 2027-01-02 16:32:38 +08:00 — Wait for the actual end of modal transitions

The interactive compositor can deliver a single final model frame after a costly preview. The modal fixture waited for two idle submissions even after the transition finished. Observe through the existing input-settled signal so slow and fast paths both inspect the final paint. Keep the intermediate-position checks, endpoint checks, button colors and completion callback assertions for both directions and both styles.

Rebuilt the production x64 host on main. Vector, loop, scheduler and native body fixtures passed. The isolated input wake, modal, retained-window and typing lifecycle checks passed together. No existing application window was changed.

## 2027-01-02 16:43:58 +08:00 — Link recurrent ARM64 indirect destinations in the x64 application runtime

Earlier Application Mode samples showed frequent register branches and returns inside Swift and Objective-C before the first page paint. Compare the fully decoded guest PC against a per-site destination directly in x64. Reuse the unused second jump slot as the guest address guard and the standard incoming link list for the native branch. Other targets continue through the existing two-way lookup. Respect address domains, execute revocation, code invalidation, polling, profiling and single stepping. Keep native publication and replay independent.

Built the production x64 host. The new fixture checks that a link is installed even for the first translated block, exercises alternating BR, BLR and RET targets, changes code and permissions, unmaps and replaces memory, and verifies BLR X30 aliasing, a linked stop at the destination, cross-domain fallback and instrumentation. Eight CPU fixtures and four isolated input, animation, retained-window and typing checks passed. No user application was restarted or benchmarked.

## 2027-01-02 16:52:48 +08:00 — Reuse stable UIKit window rasters on quiet follow-ups

A diagnostic TapLamp run showed that the previous pre-paint CA commit stamp changed between identical frames. Closing the implicit transaction after a successful submission and checking the surface identity again lets the next quiet turn recognize its own completed render. Keep a bounded full-size snapshot, sharing storage with retained IPC when enabled. Match the window, layer, context, commit, placement, alpha and viewport. Borrow an identical stack or copy matching planes around changed siblings. Recheck list edges and IME geometry, and keep the full redraw cadence independent of the cost of a cache hit. Skip the second reduced model preview and reserve reuse for quiet turns. Limit consecutive reuse to two submissions. Activation, live input, graph pulses, sampled animation and flattened multi-window output keep the full rendering path.

Rebuilt the guest runtime. A native policy fixture covered independent layer commits, identity, geometry, opacity, invalid stamps, the 64-window mask and bounded reuse. Six isolated lifecycle checks passed including two real TapLamp color changes with both fresh input paints and an observed reuse-window event, retained window updates, input wake, dialogs, modal motion and keyboard editing. Verified byte-identical staging of the UIKit bridge and the optional Metal bundle in private test directories. No app benchmark or user window restart.

## 2027-01-02 16:59:05 +08:00 — Animate packed list edges on the Windows compositor

The WinUI 3 child window normally gets viewport pixels plus narrow edge strips. Keep the header and footer fixed and translate all three list slices together under one clip. This lets DirectComposition drive wheel curves and interpolate small covered drag steps directly from input without waiting for WM_PAINT or a separate full-size list texture. Preserve guest input delivery, honor the Windows animation preference and retain the bitmap path for missing rows.

Built the x64 host with the existing main Unicorn archive. Six private-desktop fixture checks passed including both list representations, wheel reversal, fine drag, resize, cancel, layer updates and texture scroll. The packed-edge fixture uploads 53,760 bytes once, then zero for the reverse movement. These are fixture assertions, not app timing measurements.

## 2027-01-02 17:00:16 +08:00 — Run the X1 lookup region on real iOS applications

Added an opt-in Windows x64 iNT host that recognizes a three-block A64 method lookup pattern by instruction and branch relationships. Emit the guarded tail in TCG, charge the original block and instruction budgets, keep ordinary guest loads and exits, and track the tail as a code invalidation dependency. The separate build leaves the normal Unicorn host and shared VM settings unchanged.

The [IPA study](docs/ios-x1-ipa.md) and [36 timed runs](docs/ios-x1-ipa.csv) use the same 307b0f3 base and frozen UIKit runtime for patched Unicorn, X1 and the JIT-auth WSM fork with an isolated 37-bit table. Six orders per app gave Calculator medians of 12.082, 11.619 and 11.893 seconds and FileManager medians of 20.627, 20.322 and 18.322 seconds in that order. Every final RGB frame matched. Saved-state writes failed across all three hosts and Settings also showed a font fallback. Separate diagnostics recorded 217,983 and 660,356 fused traversals. The small X1 differences against Unicorn need replication before changing the default.

Verified the standalone build, 192 differential cases, tail invalidation, two eligibility guards, 18 existing Unicorn fixtures, 11 WSM Rust tests and the three-host TapLamp check. Recomputed the report values from the archived samples and checked both sets of reference pixels. All application runs used offline Application Mode.

## 2027-01-02 17:04:51 +08:00 — Forward adjacent NEON results during x64 translation

Previously sampled image processing code repeatedly widens bytes, rotates halves and multiplies the newly produced lanes. Let the TCG optimizer reuse a live 128-bit result on an exact reload of the same CPU-state slot. Keep the architectural store. Stop at scalar operations, helpers, partial stores or redefinitions of the source temporary. Include the patch in the x64 build signature.

Added a block versus single-step test across 32 input patterns with accumulator overlap, low-half output and scalar lane writes. A separate diagnostic archive confirmed forwarding occurs. The production archive passed the vector, floating point, shared TLB and RAM loop fixtures. The rebuilt host passed ten isolated desktop checks covering input, modal motion, window reuse, typing, scrolling and layer composition. No user app was restarted or timed.

## 2027-01-02 17:13:29 +08:00 — Link the taken A64 conditional edge directly on x64

Swift runtime pages in the existing page switch samples contain frequent compare, zero and bit-test branches. Use the aligned Jcc displacement as the second link when its unique forward label begins the second direct exit. Keep CMP/TEST adjacent to Jcc, preserve the slow PC write and return stub for invalidation, and keep native publication and replay separate.

Branch, compare, budget, native and indirect fixtures passed including 14,000 condition cases, 2,000 flag consumers, target replacement and execution revocation. Modal dismissal missed a middle frame once and passed on isolated rerun. No assertion was relaxed.

A single private desktop Application Mode check used 390x844, isolated accepted preferences, network off, frame markers, Metal and DirectComposition. The real Musiver screens matched at 10.89 s from welcome to the server list and 19.60 s from clicking Navidrome to the configuration form. The latter spent 17.84 s between release and compose and 0.28 s in paint. These are absolute observations, not a controlled speedup or a WinUI shell measurement. A separate first-use attempt exposed a stale welcome image after consent and was excluded.

## 2027-01-02 17:21:50 +08:00 — Pick up delayed window commits after slow UIKit input

During a first-use navigation the model changed while the outgoing screen remained visible. Separate checking for a late transaction from the expensive idle repaint. After a slow settled interaction, check the ordered window stack, geometry and CA commit IDs on the existing focus cadence without layout or rasterization. Allow a single early refresh and cancel on new input. A slow tap that has already exhausted the animation budget now returns to the main loop once after layout so the incoming tree can be committed before capture.

Rebuilt the UIKit bridge. In isolated Musiver Application Mode with Metal and DirectComposition, the first revision reached the list and form in 20.74 and 18.66 seconds. With the layout turn the same steps took 13.88 and 25.41 seconds. Both target screens matched. The trace showed exactly one layout deferral per tap and a post-input commit after the list. Performance is variable and the form remains slow. Its 22.77 seconds between release and first layout dwarfed the 0.41 second paint. In a separate diagnostic recording the main guest thread accounted for 7,876 of 10,157 samples across the form transition, and libswiftCore accounted for 3,983 across threads. Input wake, retained windows and raster reuse passed. Modal motion missed the middle sheet frame during the combined run and passed in isolation. Do not infer a stable timing win from these observations.

## 2027-01-02 17:30:31 +08:00 — Expand X1 dispatch, native execution and persistent reuse

Extended X1 through empty slots and eligible Objective-C dispatch arms. The native x64 emitter retains operands across internal blocks, assigns volatile registers by lifetime and materializes only the last live NZCV. Ordinary guest loads, branch authentication, polls and code invalidation stay under Unicorn. Keep native body caching in memory by default with optional user-bound Windows disk records. Concurrent file replacement exposed a transient rename failure, so retry the same complete file briefly and leave any conflicting destination untouched on permanent failure.

The [P1–P4 study](docs/ios-x1-native.md) compares 32 clean-home launches on the same dce4468 engine and runtime snapshot. X1 with memory reuse led Calculator at 10.015 s. WSM led FileManager at 14.151 s. All final pixels matched, with the existing state and font warnings. Protected disk reads avoided recompiling all three shapes but took more time than local generation in the single-region test.

Verified 224 differential cases, flag edges, authenticated traps and recovery, two types of code changes, stops, 18 Unicorn fixtures, 32 four-process publication rounds and repair after a persistent lock. The final build also passed both real IPA actions with and without diagnostic counters. The normal iNT host remains unchanged.

## 2027-01-02 17:50:58 UTC+08:00 — Separate X1 translation, execution and composition with SwiftUI coverage

Added opt-in host counters and guest image sampling to the two Unicorn-based hosts and a private WSM fork build. Match guest and host frame markers, separate the four wall-time components without double-counting compilation and collect a guest-clock control in reverse host order. The [P0 report](docs/ios-x1-phases.md) includes launch, first input and same-process repeats, plus separate SwiftUI, SwiftUICore, AttributeGraph, Swift runtime and Objective-C counts.

The two release IPAs and the UIKit control matched their final RGB references across 27 profiled and 27 control runs. All 108 profiled intervals balanced. Both release apps still logged state-saving permission failures and FileManager reported its existing font fallback. The WSM build passed 11 Rust tests and the comparison fixtures. Six parser tests passed, and all three hosts passed the TapLamp smoke test without phase output.

WSM spent 3.95 s more translating through the first Settings action but saved 7.12 s executing outside composition on average. X1 needed under 2 ms of translation at the median on both repeated IPA actions. Most sampled SwiftUI activity occurred between touch down and composition. Prioritize repeat-input execution and memory work before extending the region compiler. This study keeps disk reuse off and leaves the default engine unchanged.

## 2027-01-02 18:21:46 UTC+08:00 — Optimize X1 memory, indirect links and native SwiftUI workloads

Used the P0 guest samples to find reference-style atomic updates in libswiftCore and linked field-mask walks in SwiftUICore. Compile both patterns to guarded x64, keep the initial loads and exceptional paths under Unicorn, and let indirect sites learn two independently invalidatable destinations. A fault handler was keeping ordinary successful stores on the slow path. Promote only a checked writable identity RAM slot with no executable mapping, snapshot or valid-access observers. This enabled the native CAS path on both IPAs. The changes are confined to the opt-in X1 build.

The [SwiftUI comparison](docs/ios-x1-swift.md) records four balanced rounds of patched Unicorn 2.1.4, the previous X1, the new X1 and WSM's pinned Dynarmic fork, plus a separate paired memory-only control. Across 72 offline Application Mode launches, 432 submissions and all final RGB hashes matched. Calculator and FileManager whole-run medians fell 37.6% and 31.8% versus WSM. The memory-only build was close to the complete change. The additional links and native regions helped Calculator more consistently than FileManager. Keep broader memory validation ahead of default rollout. The existing state-saving and font warnings remain.

Verified 424 differential cases, additional fault, observer, stop and invalidation checks, 19 engine fixtures, disk-cache replay and concurrent publication, eight reporter tests and an independent reconstruction of all timing columns from the raw guest markers. The current-tree X1 host also passed three profiled launch and interaction checks, kept separate from the frozen comparison.

## 2027-01-02 19:35:52 UTC+08:00 — Select the iOS JIT backend in Settings

Added an independent per-profile JIT preference for new Application and System Mode launches. Unicorn remains the default. The optional x64 choices are the WSM Dynarmic fork with JIT authentication and the X1 region compiler with Unicorn for uncovered paths. The launcher checks local files, records the choice and passes a fixed identifier through WSUAP_JIT_BACKEND. Both entry points validate identifiers and use sibling executables, preserving the bundled IPA session protocol and automatic display selection.

Added iNT/tools/build-jit.ps1, CI builds and runtime packaging of both hosts, the WSM bridge and the Dynarmic license. Built the optional engines and passed the X1 differential and cache tests and WSM Rust and fixture checks. All 28 Python launcher tests passed. The isolated WinUI suite selected each backend and verified the actual TapLamp renderer process. The extracted package ran the ARM64 hello fixture on all three. The two 12-second System Mode probes confirmed serviceProfile idroid and stopped at the budget limit before Home Screen acceptance.

The running launcher and Musiver held the standard output directory open. Staged and tested the new build in build/Launcher-JIT without closing those sessions. The local host builds included concurrent desktop CPU changes, which remain separate from this commit.

## 2027-01-02 19:45:33 UTC+08:00 — WSUAP v0.1.6 for Windows x64

Published https://github.com/teamCreating/WSUAP/releases/tag/v0.1.6 from b7c1878. Built the native launcher, iOS bridge and all three iOS hosts from a detached checkout using local dependencies. Kept concurrent desktop and CPU experiments outside the release. Used the established rolling snapshot policy for Latest.

The previous CI vnode failure did not reproduce in 40 local runtime tests or five extra runs of the data operations group. Native launcher checks, extracted runtime tests and the isolated WinUI suite passed, including TapLamp on Unicorn, WSM Dynarmic and X1. Verified both archives against the tested hosts, the MSIX signature and the v0.1.5 publisher fingerprint. Confirmed all four GitHub asset digests before publication and verified the public release tag.
