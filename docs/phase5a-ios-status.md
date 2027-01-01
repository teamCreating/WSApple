# Phase 5A · iOS 系统引导与交互现状

**适用范围**　当前系统模式只用 [Lite（iDroid）](ios-system-mode.md)。本文涉及完整作业的目标、复测命令和数据仅作历史记录。Full 已搁置，相关结果不计入 Lite 验收。

2026-12-29 13:00:03 UTC+08:00

## P0-5 · 2026-12-29 独立复测

**两轮均恢复了 profiled 与 tccd 的请求和回复。Setup 仍未通过交互验收。** 第 167、181 轮在 Setup 运行前各有 19 次 Sandbox 退出，完整采集各 20 次。24C69 的签名 tccd 现在通过内建配置查询和安装，在两个新卷上各只启动一次，均未出现 Sandbox 退出。两轮 profiled 线程 2 都收到来自 tccd 的 44 字节回复并恢复。支持范围、授权条件和逐行证据见 [D1 复核](phase5a-d1-tccd-audit.md)。

同一 x64 宿主与第 181 轮的桥，724 项作业、手动首次启动、正常时钟、断网、详细 IPC。两轮均超时返回 125，无首帧、输入或响应记录。

| 本地记录 | 进程槽 / 诊断预算 | Setup 结果 |
| --- | --- | --- |
| `build/p05-tcc/boot1` | 192 / 720 秒 | 718.65 秒时子进程表 191/191，Setup 创建失败。 |
| `build/p05-tcc/boot2` | 224 / 1,050 秒 | 无进程表满。Setup PID 790 发出 532 字节请求，profiled 约 956.91 秒收到。RunningBoard 约 966.34 秒触发看门狗，随后 profiled 销毁接收端口并释放回复名称。未观察到直接回复。 |

## 第 181 轮与 P0 持续任务

**完整首次手动冷启动仍未通过 180 秒验收。** 宿主 `71fcfee`，Windows 10 x64，24C69，完整 724 项作业，新数据卷，正常时钟，断网，192 槽，390×844@3。沿用 `--boot-cpu-headroom` 和 `IUWP_BOOT_IPC_RESERVE=1`。第 167、181 轮额外记录 IPC 交付，延长到 720 秒作诊断。第 181 轮核验 219 个服务映像，Windows 记录准备 80.52 毫秒，运行含清理 723.400 秒，退出码 125。首帧、输入、客体响应均无记录。

**当时的 Full 目标**为完整保留苹果系统行为，同时使 Windows 承载这些行为的成本尽可能接近原生系统。保留一客体进程一宿主进程、时序依赖、原版注册、权限、隔离、生命周期和异常路径。不得裁剪或人为延迟服务、预置索引、伪造回复、跳过向导或改变时钟。验收从 Windows 接受请求起算，同轮看到原版 Setup 并响应真实输入，严格小于 180 秒。继续串行使用新卷，尽量只改一个变量，逐轮与同条件基线及上一轮比较有效工作量、CPU、内存、I/O、唤醒、等待和交互。缺少可比原生基准，暂不量化原生差距。

|同轮里程碑，相对 launchd 首次客体时钟，秒|167|181|
|---|---:|---:|
|lsd 首次时钟|39.00|48.20|
|第 76 个直接应用|105.58|115.26|
|首个扩展|171.34|185.63|
|第 340 个扩展|388.24|422.81|
|首次成功打开主库|390.15|424.88|
|SpringBoard 主线程恢复|390.38|425.16|
|Setup 首次时钟|499.97|581.63|
|Setup 发出 532 字节请求|508.140–508.142|589.967–590.333|
|profiled 交付|508.172–508.189|595.567–595.576|

两轮从首个应用至主库的 3,011 次 Info.plist 打开记录逐条同序，共 662 个路径。约每两秒采样一次，按相邻 Windows 采样插值，主库节点 lsd 进程累计 CPU 237.41 → 232.62 秒，周期 840.73 → 825.32 十亿，累计读 968.33 → 968.32 MiB、写 55.87 → 58.37 MiB，私有工作集 129.87 → 185.80 MiB。主库前最后一份内部计时中，调度累计 112.023 → 136.818 秒，其中等待区间 103.274 → 121.115 秒，包含日志刷新和事件等待。扩展到主库间最忙线程 Ready 仅 1/107 → 2/117 个快照。采样不能排除短时争用。墙钟减 CPU 无法直接给出等待，两个构建间也有多处差异。

第 181 轮 Setup PID 713 版本 1276，主线程等端口 2303。唯一匹配的 profiled PID 150 版本 276，工作线程 5 于第 7460 行在 a003 收取请求，获得回复权 a203。未观察到直接回复。RunningBoard PID 22 第 139381 行在 600.228–600.230 秒执行 `terminate_with_payload(713, 0xa, 0x8badf00d, ...)` 成功。launchd 第 378618 行于 600.426–600.429 秒记载 SIGKILL。profiled 第 7489 行销毁接收端口 a003 已在 602.320 秒以后。该端口与回复权 a203 不同，不能倒推销毁导致超时。第 167 轮未观察到同样的终止记录。

profiled 线程 2 早在 257.59 秒就对 tccd 监听端口 7103 两次发送 52 字节握手超时，随后等待本地 3003、远端 7303。20 次 tccd 均因 Sandbox 配置缺失退出。尚未证实这个等待阻止工作线程 5 的业务回复。保留权限检查，见 [Sandbox 审计](phase5a-d1-tccd-audit.md)。

### 第 168–181 轮取舍与复核

- `1aae28b` 合并有序端口通知查询，保留批次边界和一次性语义。稠密集合微测中位 96.88 → 66.48 微秒。第 168、169 轮 180 秒内扩展数 12 → 6，未证实整机收益。跨批次及服务启动等四种端口测试通过。
- `71fcfee` 仅在 x64 调整 ARM helper.c 的 LLVM 内联阈值。第 172 → 171 轮及反序第 177 → 178 轮，在首个到第 76 个应用、350 次同路径计数的清单区间，CPU 分别为 26.54 → 25.43 和 26.23 → 25.70 秒，墙钟 39.54 → 36.82 和 39.70 → 41.68 秒。仅确认局部 CPU 下降。x64 构建、24C69 检查、四项 Unicorn、81 项启动测试、Phase5A 和 Phase5Infra 回归通过。
- 第 170 轮隔离采样。第 173–176、179–180 轮验证物理核心预留、成批检查子进程退出和工作队列进程事件。未得到稳定收益，均未合入。第 180 轮 180 秒内到达两个扩展，第 181 轮为零，构建和日志条件不同。
- 继续按框架扫描、扩展请求服务端处理及唤醒、SpringBoard 恢复至 Setup 发起、profiled 的工作队列和权限握手分别归因。用 `iNT/tests/boot_ipc_waits.py` 复查身份与回复权，按同轮 workers 和 startup.stderr.log 的客体时钟界定事件。

## 第 167 轮历史记录

2026-12-29（UTC+08:00）｜第 167 轮 · 宿主 `97e4901` · 等待分析 `002ea0f`｜Windows x64 · iOS 27.3 · D27AP 24C69 · RTX 3050 Laptop GPU

**完整首次手动冷启动未通过 180 秒[阶段验收](phases.md)。** 第 165、167 轮在延长诊断中均取得应用索引映射并启动原版 Setup。随后 Setup 等待 profiled 的业务回复，720 秒内没有可验证的可见首帧或输入响应。预置主屏和精简作业的历史结果采用不同条件，单独列出。

## 正常时钟下的冷启动与实际等待链

第 163–167 轮均为 24C69、手动首次、全新数据卷、完整作业、正常时钟、192 槽、断网、390×844@3。启用 `--boot-cpu-headroom` 与 `IUWP_BOOT_IPC_RESERVE=1`。保留原服务配置和权限检查。下表的清单进度按相同顺序成功打开的 76 个不同应用 Info.plist 统计。时间相对 launchd 首次时钟。进程 CPU 来自相邻 Windows 宿主采样，包含同进程此前的代理活动。

| 180 秒完整跟踪 | 第 76 份清单（秒） | 最近采样偏差（秒） | lsd 进程 CPU 秒 | 周期（十亿） | 私有工作集 MiB | 180 秒内扩展数 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 163，`88cf687` | 113.516 | +0.449 | 44.27 | 156.25 | 169.38 | 0 |
| 164，`97e4901` | 102.171 | +0.401 | 39.55 | 140.41 | 169.44 | 0 |
| 166，隔离实验 | 107.835 | +0.091 | 39.59 | 137.89 | 170.32 | 10 |

第 164 轮只改变 x64 上 ARM 辅助函数编译单元的内联阈值。第 163 轮在采样点有 259 次硬缺页，第 164 轮为零，不能把全部变化归于内联。第 166 轮还调整了翻译块入口分支并记录新工作线程端口，未合入主线。该轮 SpringBoard 的线程 2 持有端口 `2603`，在 264 字节请求发出后等待回复。主线程等待的锁值为 `2602`，按 `ulock.hpp` 还原的持有者为 `2603`。其他轮次的线程号可能不同。三轮均无可见首帧、输入或客体响应。

### 第 165 轮的 720 秒延长诊断

同一主程序和桥复跑第 164 轮，只延长超时。路径相对 `build/phase5a-all-165/`。时刻采用相邻客体时钟包围事件，与 Windows 请求至输入响应的时长分开。

| 事件 | 时间（秒） | 本地证据 |
| --- | ---: | --- |
| SpringBoard 发出 264 字节请求 | 73.409–73.410 | `workers/27.stderr.log:3718` |
| 主线程等待持有者端口为 `3f03` 的锁 | 116.003–116.011 | 同文件第 10133 行 |
| 打开第 340 个不同的 ExtensionKit 扩展清单 | 402.287–402.296 | `workers/105.stderr.log:327220` |
| lsd 打开主 csstore，随后收到 PID 27 的请求 | 404.347–404.493 | 同文件第 331713、331839 行 |
| 线程 4 收到 lsd 的 3,686,400 字节映射，主线程恢复 | 恢复在 404.552–404.567 | `workers/27.stderr.log:13910,13938–13939` |
| Setup 首次读时钟 | 515.614 | `workers/645.stderr.log:10` |
| Setup 发出 532 字节请求，profiled 收到 | 523.570–524.052 | `workers/645.stderr.log:5101`、`workers/164.stderr.log:7548` |

本轮核验了 213 个服务映像。Windows 客体运行 722.746 秒含清理，退出 125，未记录到 `system-paint`。主线程在上述锁上等待约 288.55 秒，lsd 在主库打开附近累计使用约 241 秒进程 CPU。只减少调度等待仍不足以达到 180 秒。

### 第 167 轮的详细 IPC 记录

用与第 165 轮相同的主程序（SHA-256 前缀 `b946397d9902`），在独立采集脚本中启用 `IUWP_BOOT_IPC_TRACE`。详细交付记录会改变日志格式，只用于诊断。未修改主线验收脚本。本轮 Windows 运行 722.605 秒含清理，退出 125，无首帧、输入或客体响应。以下行号相对 `build/phase5a-all-167/workers/`。

- `106.stderr.log` 第 334829 行为批量交付。其中来自 PID 27 的 264 字节请求在 lsd 内获得回复权 `29203`。第 334857 行实际发送成功。`27.stderr.log` 第 13396 行记录 3,686,400 字节映射交付和线程 4 恢复，第 13427 行主线程约 390.38 秒恢复。
- `631.stderr.log` 中 Setup 第一次读时钟在 499.967 秒。第 5201–5202 行，508.140 秒左右，发出 532 字节请求并等本地端口 `2303`。在 `152.stderr.log` 第 11977 行，508.172–508.190 秒，profiled 的工作线程 5 已接收来自 PID 631、映像版本 1131 的请求，客体交付成功，回复权为 `9f03`。到采集结束，未观察到从该回复权发送，也未观察到 Setup 主线程恢复。不能排除转交回复权或其他未追踪路径。
- profiled 的线程 2 更早查找过 `com.apple.tccd`。对监听端口 `7003` 的两次 52 字节握手均超时，线程在第 11575 行等待，远端提示为 `7303`。20 次 tccd 启动均报 `profile not found`。这是不同线程的等待，尚未证明它是缺少业务回复的唯一原因。保留 [D1 权限审计](phase5a-d1-tccd-audit.md) 的约束，不能直接返回策略加载成功。

```powershell
python -B iNT/tests/boot_ipc_waits.py build/phase5a-all-167 > build/p0-morning/ipc-167.json
```

核查 `pending` 中 PID 631 的 `uniqueStage` 和 `translatedReplySends`。在 `processes` 中找 PID 152 的 `otherWaits`，按 `timedOutHandshakeLine` 对照同一映像的 `xpcHandshakes`。只有端口、绑定与记录顺序都符合时才显示关联。

## 已验证到哪一步

| 场景与本地证据（`build/` 下） | 已验证 | 仍缺什么 |
| --- | --- | --- |
| 预置主屏、CPU 合成，`phase5a-home6-12-20261226-1103`、`phase5a-home9-12-20261226-1243` | home6 触控图标后启动 Preferences，截图可见“设置”界面。home9 再次记录主屏和“设置” | 两轮均未核实设置首帧同步、返回主屏和再次激活 |
| 预置主屏、GPU 合成，`phase5a-gpu-current-u` | 主屏截图与 DirectComposition 提交匹配，窗口上传 0 字节 | 图标仍有占位内容，未在本轮验证触控往返 |
| 精简冷启动，`phase5a-battery-06`，标签 `baseline/24c69-powerd-battery` | powerd 和 batteryintelligenced 映像通过核验。D3D12 零上传上屏 **164.281 秒**，正常关窗。画面可见状态栏、信息按钮及手势条 | 禁用了 691 个缺少程序的作业。只验证到欢迎层，未确认进入主屏 |
| 扩展冷启动，`phase5a-all-104` 至 `106` | 每轮均核验 13 项首次启动关键服务映像，AppleKeyStore 查询成功，选中 RTX 3050 | 未观察到索引映射回复、Setup 启动或系统上屏。服务 API 就绪度和主屏交互待验证 |

前三项均为 64 个进程槽位，停用缺失作业。预置主屏两项使用时钟除数 12 并跳过首次设置。精简与扩展冷启动均使用除数 4、离线、BGRA8、`390x844@3`，不预置主屏。历史截图与操作记录见 [walkthrough](../walkthrough.md) 中的 home6、home9、gpu-current-u 和 battery-06。各轮分别判定，不能拼成一次完整启动。

## 宿主入口与首次连接

第 117、118 轮均为正常时钟、完整作业、手动首次、新卷、192 槽、断网、可见窗口，180 秒执行预算。宿主 SHA-256 前缀分别为 `ddd36d17` 和 `53121dfd`，桥均为 `751e55a8`。第 118 轮让标准输出和错误均重定向到磁盘或管道的直属系统服务使用 `DETACHED_PROCESS`。两轮都以 `budget-timeout` 退出 125，均无可验证的面板首帧。

**同一批 167 个服务标签的分段耗时**，单位为毫秒。P50 取中位数，P95 取升序第 159 个值。数据为每轮一次启动中的跨服务分布。

| 初始 xpcproxy 阶段 | 117 P50 | 118 P50 | 117 P95 | 118 P95 |
| --- | ---: | ---: | ---: | ---: |
| Windows 创建至子入口 `creation_age_us` | 2,290.954 | 135.067 | 7,531.347 | 1,151.074 |
| `Process::load` 外层 `load_us` | 460.003 | 674.017 | 2,841.160 | 5,201.192 |
| 其中 `bootBridge()` 的 `dll_us` | 341.040 | 267.476 | 2,536.123 | 3,728.331 |
| 其中 DLL 返回至附着完成 `attach_us` | 0.291 | 0.315 | 33.552 | 1,691.794 |

**复算口径**　在 `build/phase5a-all-{117,118}` 分别按 `phase5a.json → services → attempts` 的 PID 匹配 `startup.stderr.log` 中成功返回的 `suspended=0`。取 `workers/<pid>.stderr.log` 中首个 `trap[-3]` 前的直属平台 `xpcproxy` 映像、唯一 `boot-attach` 记录及 `boot-timing.json` 的 `workerLoads` 中 PID 和版本一致的 `initial=1` 装载样本。每标签取最后一个匹配尝试，两轮取交集。创建至入口含宿主发布与恢复线程前的时间。后两行嵌在装载区间内，分位数不可相加。

附着超过 1 秒的由 1 个增至 14 个。部分路由行打断了原始身份记录，按标签配对只用于定位。仅保留两轮所选尝试均有 `imageVerified` 的 115 个标签，附着 P95 仍从 57.243 升至 1,568.204 毫秒，但装载中位数从 168.345 降至 129.120 毫秒。可优先调查长尾，不能认定所有服务的装载都变慢了。

**整机进度**　按 launchd 首个时钟样本起算，180 秒内 lsd 成功打开的 `/Applications` 直接子包清单去重数从 18 降至 12。两轮 [boot_timing.py](../iNT/tests/boot_timing.py) 的 `pollSamples` 分别覆盖 163、160 个 PID，最后累计快照共 512,512 和 451,072 次扫描，`pollUs` 合计 523.58 和 618.34 秒。这些并行区间包括 IPC 等待与抢占，不能当成 CPU 秒。缺样、未满报告周期和活动队列另计，扫描次数也无法说明多少次唤醒无效。

**补充观察**　第 119 轮本地探针（`build/phase5a-profile119/metrics.patch`，宿主 `97156761`，同一桥）去掉逐调用跟踪与路由，保留部分计时和独立日志。第 118、119 轮的 `startup.stderr.log` 与全部 worker 标准错误文件合计分别为 91.88、1.11 MiB。第 119 轮 lsd 111 的 `metric-plist` 在 launchd 首次采样后的 180 秒内只见 3 份不同的直接子包清单。采集器超时，无宿主退出码，未核验首帧。

在 `build/phase5a-all-119/workers` 全部可读的 194 条 `boot-attach` 中，74 条的 `attach_us` 超过 10 秒。例如 PID 153、185 的代理分别耗时 27.659、30.314 秒，随后换入 iconservicesagent 和 installd。这一组只统计已输出计时的连接，未按上表的 167 个标签配对。二进制、采样和路由同时变化，不能据此推断日志开销的大小或方向，也不能当作正式 Metrics 基线。

下一步按[运行成本与架构提案](phase5a-runtime-design.md)在相同构建中分离采证和首次连接计时，同时保留下面的映射与交互检查。

**后续观察。** 第 120–122 轮共配对 690 条首次接入记录。111 次管道往返超过 100 毫秒，其中 105 次过半时间花在客户端写完请求至服务端准备首次读帧之间。优先检查接收方何时能工作。

第 123、124 轮使用同一宿主 `97156761` 和桥 `b692b91c`，分别开启和关闭接收线程预备。按最终映像路径与 UID 唯一匹配、排除挂起任务后，共 137 对。首次接入 RPC 的 P95 分别为 **0.53 毫秒和 14.26 秒**（客户端写入至收到回复，线性插值）。两轮都因 180 秒预算耗尽退出。各设置只有一轮，不能推断整机提速比例。后续按[总体架构](ios-architecture.md)继续核对装载、索引可用及首次可见响应。

## 第 116 轮正常时钟手动首次启动

`build/phase5a-all-116` 使用独立新卷、完整作业策略、192 个进程槽位、断网、原始显示偏好和可见窗口。采集器超时，未取得宿主退出码。核验到 158/724 个映像，没有可验证的系统首帧、Setup 启动或输入响应。

以 launchd 第一次 `trap[-3]` 采样为参照，用事件两侧的采样夹出时间范围。这些时间仅供定位，不能代替从启动请求开始的计时。

| 相对秒数 | 位置 | 观测 |
| --- | --- | --- |
| 111.702–111.706 | SpringBoard 27，第 3803 行 | 发起 `com.apple.lsd.mapdb` 服务查找 |
| 184.109–184.457 | lsd 110，第 24293 行 | 成功替换 `SystemDataOnly` 索引，已超过 180 秒。未观察到主索引替换 |
| 184.902–184.909 | lsd 110，第 24517 行 | 给 cfprefsd 100 的 360 字节请求。路由 `seq=37887` 只见入队，采集结束前未见出队或回复 |

该轮只观察到 GPU 探针。另用同一 ReIms DLL 和独立的 `system_gpu_panel` 测试验证了应用与系统面板均使用 D3D12，系统面板上传 0 字节。完整启动需用匹配截图和窗口帧的 `system-gpu painted` 记录确认后端。

采集器支持为 F8 上滑记录请求相对时间。手动路径关联 Setup 恢复后的显示帧，跳过和复用路径关联已验证的“设置”往返中的返回主屏动作。此测试包含等待触发操作的时间。用 `python iNT/tests/boot_acceptance.py --run build/phase5a-all-116` 可复核失败分类。报告中的清单数量只统计指定目录直接子包成功打开的 Info.plist，各进程实例分列。

## 第 104–106 轮扩展冷启动

每轮使用全新数据卷、192 个进程槽位，保留固件作业策略，执行预算 240 秒。[图形回归](../iNT/tests/boot_regression.py)要求从窗口启动到同一帧的 RTX 3050 零上传上屏 **小于 180 秒**。还需核对截图内容、指定服务和退出结果。GPU 探测成功只说明选到了设备。

| 轮次 | 已核验映像 / 跟踪标签 | 额外指定映像 | 第 180 秒已扫描应用 | 扫到第 76 个应用 | 退出分类 |
| --- | ---: | ---: | ---: | ---: | --- |
| 104 | 191 / 724 | 4 / 4 | 40 | 205.32 秒 | `budget-timeout`，宿主退出 125 |
| 105 | 186 / 724 | 3 / 4 | 20 | 232.94 秒 | `collector-timeout`，无宿主退出码 |
| 106 | 186 / 724 | 3 / 4 | 57 | 196.99 秒 | `collector-timeout`，无宿主退出码 |

- **映像核验**按服务标签计数，包含按需作业。第 106 轮还有 531 项未见启动尝试，7 项尝试后未核验目标映像。四项指定服务为 powerd、batteryintelligenced、powerexperienced 和 audiomxd。后两轮仅 batteryintelligenced 停在 xpcproxy，未见目标映像崩溃。与此同时，symptomsd 从第 104 轮的代理阶段推进到以 UID/GID 24/24 执行目标映像。
- **扫描计时**以 launchd 首个 `trap[-3]` 为起点，按 [boot_timing.py](../iNT/tests/boot_timing.py) 的 24 MHz 时钟和除数折算。取 lsd 首次成功打开各应用 `Info.plist` 前最近的时钟记录，按应用去重。第 76 项是本轮扫描计数，不能据此判定索引已发布。此计时与窗口上屏计时起点不同。
- **对照限制**三轮固件根哈希相同（`f52145c276b1…`）。第 105、106 轮宿主和桥均相同（`832a81f7ac13…`、`e962df950244…`），第 106 轮将固件根和运行目录从 D 盘移至 C 盘。两次扫描耗时差异不足以确定原因。第 105 轮 SpringBoard 第 41 个事件是 `commcenter.xpc`，另两轮是 `dmd.policy`，跨轮应按请求名称与回复权匹配。

## 第 104–106 轮提出的问题

1. **找出 lsd 何时能取出映射请求。** 三轮 SpringBoard 的 264 字节 `com.apple.lsd.mapdb` 请求在 `boot-routes.log` 中分别为 `seq=32435`、`29330`、`23315`。截至各自日志末尾均只见入队，未见同序号出队或对应 `reply_to`。第 106 轮可从 `workers/27.stderr.log` 第 8478 行和 lsd 的 `workers/121.stderr.log` 对读。该轮路由为 `transit=1 carrier=121/243`，还需检查接收权移交。对齐建库、缓存替换、接收与回复时间，区分建库耗时与消息等待。现有证据不足以认定具体根因。
2. **映射返回后，追踪 Setup 的下一次等待。** [第 93 轮长测](phase5-ios.md#expanded-d27ap-evidence-through-run-97)中，Setup 收到 SpringBoard 回复后，约 1354.72 秒向 profiled 发送 532 字节请求。对端已取出，但到 1381.5 秒 RunningBoard 终止 Setup 时仍未见预期回复。tccd 的沙盒配置加载失败是待查线索。长测只用于定位后续阻塞，不能计入 180 秒验收。
3. **同轮核对画面和操作。** 先核对窗口、面板、GPU 提交和截图的帧身份，再记录首次设置、主屏响应、点开“设置”、上滑回主屏、再次激活。保留输入和前后台日志，区分同进程恢复与冷重启。检查 `settingsRoundTrip` 和 `exitClassification`，按[采证说明](../iNT/docs/TESTING.md#ios-5a-进程证据)复核实际画面。

## 复查入口

先读各轮的 `regression.json`（时限、指定服务、哈希）、`phase5a.json`（映像、界面、应用和退出）、`ipc-waits.json` 和 `boot-routes.log`（等待与路由）。用 `springboard-progress.json`、`boot-timing.json` 及进程日志定位耗时。本地固件和原始证据不随 Git 提交。

在仓库根目录用 PowerShell 7 执行。第一条检查已有基线截图和日志。第二条会实际启动第 106 轮配置，依赖本机同名固件根及配套运行目录，输出到新的证据目录和数据卷。需要额外计时计数器时，仅为测试进程设置 `IUWP_PROFILE_TRANSLATION=1`。若完成面板捕获，正常关闭窗口。

```powershell
$python = './iNT/.venv/Scripts/python.exe'
& $python -B iNT/tests/boot_regression.py build/phase5a-battery-06

$id = [guid]::NewGuid().ToString()
& $python -B iNT/tests/boot_24c69.py "build/phase5a-all-$id" `
    --candidate build/full5a-bundles-24C69 --candidate-runtime build/regression-24C69-all105-nvme `
    --expanded-services --expanded-process-limit 192 --symptomsd-role --fresh-data-dir "build/phase5a-var-$id" `
    --require-daemon com.apple.powerd --require-daemon com.apple.batteryintelligenced `
    --require-daemon com.apple.powerexperienced --require-daemon com.apple.audiomxd
```

基线重放和早期对照见[历次实测](phase5-ios.md#compare-one-service-against-the-24c69-gpu-baseline)。[Windows ARM64 组件包](../iNT/tools/phase5a-arm64/README.md)仅覆盖组件测试。[Phase 5B 独立窗口](phase5b-ios.md)与 Phase 6 的跨窗口移交分别验收。

## 2026-12-28 进展更新（Runs 111–115，`8c66952`）

### System Mode GPU 加速

System Mode 与 Phase 5B 共用同一个 **`wsm_reims.dll`（`WSM_REIMS_DLL`）Metal → Vulkan 后端**，区别仅在宿主侧呈现封装层：
- Phase 5B：`Runtime/iUWPGPU.bundle` (arm64) → `iNT/src/windows/gpu_app.hpp` → `wsm_reims.dll`（Vulkan）
- Phase 5A：`Runtime/System/iUWPGPU.bundle` (arm64e) → `iNT/src/windows/gpu_process.hpp` + `iNT/src/windows/gpu_broker.hpp` → 同一个 `wsm_reims.dll` + D3D11/DXGI 共享纹理（`SHARED_NTHANDLE` + `ID3D11Fence`）+ DirectComposition 零上传 scanout
- 实测日志持续确认：`system-gpu adapter=NVIDIA GeForce RTX 3050 Laptop GPU luid=1260a scanout=1`（Runs 111–113）。

### 关键修复与实测对比（`divisor=4`，`192` 槽位，原生作业策略）

- `9f85205`（`--slim-bridge-fix`）：将 `wsapple-vgpu` / `wsapple-display` 放入 `wsapple-ipc` 默认启用的 `desktop` feature，并在 `iuwp-phase3` 中关闭（不影响 `wsm`/5B）。`iuwp_phase3.dll` 从 `1,953,792` 降至 `1,762,816` bytes，移除 `user32`/`gdi32`/`dxgi`/`d3d12`/`oleaut32` 静态导入。
- `8c66952`（`--serve-prio-fix`）：将 `iNT/tools/wsm/phase3/boot.rs` 中 `serve_child` IPC 服务线程提升为 `THREAD_PRIORITY_ABOVE_NORMAL`，消除与 `ABOVE_NORMAL` worker entry 线程的优先级反转。

| 轮次 | 配置 | 预算 | Verified/724 | `lsd` 扫描进度 | `dll_ms` p50 | `attach_ms` sum / p90 | `.iuwp-boot-memory.bin` | 退出 |
| --- | --- | ---: | ---: | --- | ---: | --- | --- | --- |
| 111 | `boot-attach-fix` (`14fb409`) | 240s | 159 | 4 `.app` | 1,644.7 ms | 444.0s / 10,415.4 ms | v2 103,817 B | `collector-timeout` |
| 112 | `slim-bridge-fix` (`9f85205`) | 240s | 181 | — | 460.3 ms | 1,418.4s / 17,382.9 ms | v2 160,993 B | `collector-timeout` |
| 113 | `serve-prio-fix` (`8c66952`) | 240s | 185 | 113 `.app` + 11 `.appex` | 205.7 ms | **3.90s / 1.8 ms** | v2 186,319 B | `125` |
| 114 | `serve-prio-fix` (`8c66952`) | 420s | **194** | **113 `.app` + 192 `.appex`** | — | — | v2 293,667 B | `125` |

### C1 持久化 `reuse-data` 实测（Run 115）

在 `build/phase5a-var-114`（`v2`、`293,667 B`、`5,528` owners、`289` MCM identities）上执行 `--boot-mode reuse-data`（60s，`divisor=4`，`build/phase5a-reuse-115`）：
- `system-data persistence pruned 1821 dead owner slot(s) and 0 identity slot(s) (3707 remaining)`
- 压缩写回 `214,656 B`（`v2`，`3,741` owners，`289/289` MCM identities 完整保留，0 错误、0 忽略）。

### 仍未达标项（继续推进）

1. `full5a-bundles-24C69` 递归统计有 117 个 `.app` 和 836 个 `.appex`。第 114 轮跟踪到其中 305 个包，未观察到索引替换。单靠包访问次数无法判定注册完成度，也无法区分执行器、IPC 等待和日志开销。
2. `.csstore` 写出并回复 `SpringBoard` 后，需继续验证 `tccd`（`__mac_syscall("Sandbox", 0x16)`）及 `Setup → profiled` 532B 请求。
3. 目标应用本地 7/8 就绪，`交路查询`（`moe.railway.ios`）IPA 仍缺失。
