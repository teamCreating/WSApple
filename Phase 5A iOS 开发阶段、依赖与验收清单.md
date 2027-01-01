按 2026-12-28 的 [仓库快照与第 104–106 轮记录](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/docs/phase5a-ios-status.md)拆分。以下是拟议工作和验收方法，尚未执行。所有系统模式阶段统一使用 [Lite（iDroid）](docs/ios-system-mode.md)，保留权限检查。Full 已搁置，历史完整作业记录不作为 Lite 基线。

# 从哪里开始

先让 SpringBoard 在完整系统中拿到应用索引。与此同时核实三个原版应用包、建立可复用的数据卷测试、检查系统进程联网。不要等到主屏跑通才发现应用缺包或无法联网。

| 工作 | 先决条件 | 能交付的结果 |
| - | - | - |
| A　启动计时和实测基准 | 可立即开始 | 能区分首帧、可操作、超时和崩溃 |
| B　建库和 IPC | 可先读旧日志，改动用 A 复测 | SpringBoard 收到有效映射并继续运行 |
| C　系统数据与启动选择 | 与 B 并行，完整验证需要 B | 首次手动、首次跳过和日常重启可分开验收 |
| D　向导与主屏 | B、C，图形与输入短测可先做 | 向导能操作，主屏可打开“设置”并返回 |
| E　原版应用与联网 | 包来源和网络现在查，交互依赖 D | 五款原版应用逐项通过 |
| F　Windows 安装 IPA | 可先确定安装接口，联调依赖 B、C、D | 热安装、关机导入、重启保留和卸载 |
| G　整体验收 | D、E、F，计时贯穿各阶段 | 三类启动记录与八款应用结果可复查 |

# A · 先建立完整系统的计时基准

**A1　补齐三种启动用例。** [phase5a.py](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/tests/phase5a.py) 当前固定断网并创建新数据目录。增加手动首次、跳过首次、复用已设置数据卷三种测试配置。每轮证据独立保存。检查固件和数据目录隔离，拒绝同一数据卷被多个会话并发写入。

**A2　记录用户实际等待的时间。** 建议以 Windows 接受启动请求为起点，用宿主单调时钟记录启动、系统绘制、首次有效输入和客体响应。通过固定测试动作确认界面可用，避免把人工停顿算进启动耗时。另记固件准备、采证校验和 GPU 提交时间。旧的窗口首帧计时继续保留供诊断。

**A3　校准正常时钟。** [main.cpp](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/main.cpp) 只在除数大于 1 时输出时钟倍率，[boot_timing.py](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/tests/boot_timing.py) 在处理首个时间点前需要倍率。补齐正常时钟记录及解析测试。正式计时建议使用除数 1。旧的除数 4、断网和 BGRA8 结果单列，不混算。保留可见窗口、实际输入、图像和进程身份记录。

**通过条件。** 能在完整固件配置下分别给出三种启动的实际结果或首个阻塞。仅选中 GPU、显示静态欢迎层、输入进入队列均不得判为可操作。区分宿主预算退出、采集器超时和进程异常，保留逾时记录。

# B · 优先解除应用索引等待

**B1　对齐现有日志。** 先查第 106 轮 SpringBoard 第 8478 行、lsd 进程 121 和路由 23315，再对照第 104、105 轮的 32435、29330。分开记录应用清单、扩展注册、两份索引替换、消息入队、接收权移交、出队及回复。第 84 轮索引发布后才出队，可作为已走通样本。不能仅凭消息大小或最后一次服务查询确定原因。

**B2　根据证据分流。** 如果尚未发布索引，沿 lsd 对 installd、容器服务、偏好和图标服务的同步请求找最长等待。若已发布但未取出请求，复查 [IPC 桥](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/tools/wsm/phase3/bridge.rs) 的接收权移交与唤醒。若已回信，再查 SpringBoard 收件、线程恢复和后续请求。用 [boot_ipc_waits.py](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/tests/boot_ipc_waits.py) 与原始路由交叉验证。

**B3　先验证容器目录改名的长等待。** [mutations.hpp](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/vfs/mutations.hpp) 的路径查找与 Windows 提交已有分段计时。对比空闲和完整启动负载，在真实请求时间段核对阻塞、锁持有、缺页和重复文件访问。每次只改一个已证实的原因。保留原子替换、权限、失败回滚和同步语义。

**B4　按测量结果优化执行器与通信。** 区分客体执行、翻译、宿主等待、消息传递和日志开销。对可复现的重复工作增加最小回归测试，再测同一系统根。不得通过裁掉应用、跳过扩展、预灌别处的索引或推迟服务启动取得成绩。

**通过条件。** 全新卷可生成有效索引，SpringBoard 获得映射并继续。记录到达映射和下一次用户可见响应的时间。若映射到达已超过 180 秒，继续优化并保留后续功能诊断，不计为启动达标。

# C · 首次设置与日常数据卷

**C1　验证真实重启。** 宿主已有 --system-data 挂载和写入测试。[BootMemory](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/vfs/boot_memory.hpp) 中部分文件归属和扩展属性只在一次启动内有效。先关掉整个进程树，再挂载同一卷，核对偏好、容器访问、应用登记和索引。仅为确实需要跨重启的状态补持久化或可复现的恢复机制，避免跨环境串用。

**C2　分离首次设置选项。** 手动路径保持初始状态。一键跳过只在创建环境时用默认配置完成必要初始化。现有 --prepare-home-prefs 同时修改语言、锁屏、迁移和渲染偏好，不能整体照搬。检查初次中断重试、第二次启动不重置已有设置、两个环境互不影响。

**通过条件。** 两个新卷分别进入手动和跳过路径。完成后关闭重开，确认设置保留、用户文件可读、应用容器权限正确、首次向导不重复出现。日常冷启动使用同一卷和全新的宿主进程。

# D · 两条首次启动路径与主屏交互

**D1　手动设置。** 对照第 93 轮追踪 Setup 与 SpringBoard 的握手、向 profiled 发送的 532 字节请求、对端处理及 RunningBoard 终止时刻。另核实 tccd 的沙盒配置和实际依赖。保留看门狗及权限策略。验收时上滑进入向导，验证选择操作引起对应页面变化，再单独完成设置并进入主屏。

**D2　跳过与日常主屏。** 复用 [面板](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/darwin/boot_panel.hpp)、[指针输入](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/windows/window_pointer.hpp) 和 GPU 观测。核对同一帧的 backboardd、窗口提交及截图。主屏能响应触摸，点开“设置”、上滑返回并再次激活。核对 settingsRoundTrip、实际画面与前后台事件，区分同进程恢复和重新启动。

**通过条件。** 首次手动在 180 秒内到可操作向导，日常冷启动在 180 秒内到可操作主屏。一键跳过建议同样在 180 秒内到可操作主屏。首次手动设置的人工填写时间另计。GPU 零上传单独报告，不能替代交互验收。

# E · 原版应用和系统联网

**E1　立即核对资源。** 按 [提取清单](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/tools/firmware/phase5a.paths) 逐个比对原版应用的包标识、可执行文件、版本、签名、资源和扩展。设置与电话已有主程序。Safari、照片和备忘录在当前根只有占位资源，需核对匹配固件的 OS、AppOS、SystemOS 和可用的授权应用包。记录缺的是文件、资源还是运行能力，缺包的项目保持待验证，其他应用继续。

**E2　先跑通设置与电话。** [boot_signing.hpp](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/security/boot_signing.hpp) 对特定签名类别的系统应用只列出 Setup 和设置。逐应用核对真实启动类别、标识及容器规则。设置验证改动保留和主屏往返，电话先验证拨号盘输入与删除。真实运营商通话建议另列后续适配。

**E3　系统进程联网。** 当前宿主能解析网络参数，但 [system_process.hpp](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/src/darwin/system_process.hpp) 和 main.cpp 只在独立应用子进程路径中传递网络模式。先验证实际系统进程及其工作进程的联网策略，再按环境补齐传递。正常时钟下核对离线拒绝、联网 DNS、TLS、真实响应和断网后的错误显示。保留证书验证与环境隔离。

**E4　逐应用联调。** Safari 测 HTTPS 网页加载、滚动和历史导航，核对 WebKit 进程。照片用已知本地样本验证图库权限、读取、缩放和切换。备忘录测试中文输入、编辑、保存和重启读回。每款都从主屏进入并返回，保留应用进程和界面记录。云同步、智能分类及高级编辑建议后补。

# F · 从 Windows 安装和卸载 IPA

**F1　接入目标系统环境。** [ipa.py](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/iNT/tools/ipa.py) 已能预检和管理独立应用库，[wsapple.ps1](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/wsapple.ps1) 已区分 iOS 与 IPA 入口。复用格式检查，先用 Calculator 验证一个受支持的包能由目标系统识别。核对应用身份、签名条件和容器，不把独立应用库记录当成已安装凭据。拒绝错误包及跨环境请求。

**F2　优先跑通热安装。** Windows 选定运行中的环境并提交 IPA。由该会话处理安装请求，跟踪安装服务、容器分配、LaunchServices 登记、SpringBoard 图标更新。保持同一 iOS 会话，图标出现后直接点开并完成计算。安装失败要区分预检、系统拒绝、登记和图标刷新阶段，重试不得出现重复图标。

**F3　关机导入与恢复。** 目标环境关闭时保存待安装请求，下次启动由同一安装流程处理。分别测试正常启动、中途退出、同一请求重试和另一个环境启动。只在登记确认后报告安装成功。带待安装项和不带待安装项的启动时间分列。

**F4　应用数据和卸载。** FileManager 测中文内容编辑、取消、保存与重启读回。交路查询测嵌入框架加载和联网实查。三款应用都测主屏往返与卸载，确认系统登记和图标移除，重启后不再出现。异常中断不得损坏既有数据或其他环境。独立窗口测试继续做兼容性回归。

# G · 联合验收与后续 PR

**G1　固定条件。** 记录提交、宿主型号和系统版本、固件根与运行文件哈希、进程上限、网络策略、客体时钟、数据卷状态和主机负载。完整配置不使用缺失任务过滤。发生安全保护、超时或崩溃时保留结果与原因。不要将不同轮次的最佳值拼成一次成功。

**G2　建议的验收矩阵。** 每类启动在相同硬件上独立重复 3 次，列原始值和最慢值。记录首次向导响应、跳过后的主屏响应、日常冷启动主屏响应。对照安装前后和带待安装项的结果。将 8 款应用分别列为通过、部分通过、失败或待验证。该重复次数属于建议的验证方法。

**G3　回归入口。** 离线先跑 ./test.ps1 -Suite Phase5Infra 与 ./test.ps1 -Suite Phase5A，再按变更选择 test_boot_timing、test_boot_ipc_waits、test_boot_regression、test_phase5a、native_memory、system_gpu_panel 或 Phase3。完整启动另用 A 中扩展的采证流程。网络和安装更改还应复测 [Phase 5B 独立窗口](https://github.com/teamCreating/WSApple/blob/a7c43ca8f2a95197bee541f7cab31f1973893101/docs/phase5b-ios.md)。

**G4　交付记录。** 每项变更在 walkthrough.md 记录带 UTC 偏移的时间、思路和实测，以 A-BenLi06 的身份分别提交。保存日志、截图、输入响应、超时分类、包缺口和复测条件。固件、用户数据和原始安装包留在本机。

**后续 PR 的划分。** 电源状态和电池预测的深度模拟已确定后补。建议另拆地点学习与地图预取、统计与实验、无线质量分析、金融后台、动态壁纸与小组件。保留原版启动和既有实现。若某项造成关键请求无法回复、反复崩溃或基础应用无法运行，只将对应兼容修复提回本期。
