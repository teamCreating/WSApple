# 测试与验收

在 PowerShell 7.3 或更新版本下，从仓库运行 `./build.ps1 -Test -Library` 准备 x64 宿主、客体探针和应用库。构建 ARM64 离线验证包时加 `-Arm64`，按 [README 固件说明](../README.md#运行开发原型)准备可信系统目录。需要跨进程服务时，另按 [WSM 构建说明](../tools/wsm/phase3/README.md)安装配套的桥和会话守护程序。

`test.ps1` 使用已有探针和构建产物。每次调用生成唯一的 `build/test-results/<ID>/results.json` 及各用例日志。使用 `-Case` 可在所选套件中限定用例名称。结果区分 `passed`、`failed` 和 `unavailable`。进程返回 0 表示所有选定用例成功，1 表示至少一项失败，2 表示没有失败但部分用例缺少条件。报告记录检出的源提交，二进制来源还需查对应构建记录。

当前交互和发行物实测在本机 Windows 10 x64 上进行。验证前台键鼠、文件拖放或输入法时使用项目自己的测试应用和临时应用库。报告标明实际平台、DPI 及测试路径。

```powershell
./test.ps1 -Suite Quick
./test.ps1 -Suite Kernel
./test.ps1 -Suite Framework -Sysroot .cache/sysroot
./test.ps1 -Suite Services -Sysroot .cache/sysroot -TrustSysroot .cache/trust-launch-24C69 -TrustChain .cache/public-netprobe/public-chain.plist
./test.ps1 -Suite Performance -Sysroot .cache/sysroot -AidokuIpa .cache/aidoku-local/Aidoku-v0.9-4.ipa
./test.ps1 -Suite SystemBoot
./test.ps1 -Suite SystemBoot -BootSysroot $bootRoot
./test.ps1 -Suite Platform
./test.ps1 -Suite Platform -PortableZip build/iNT-portable-win-x64-firmware.zip -Sysroot .cache/sysroot
```

| 套件 | 覆盖与运行条件 |
| --- | --- |
| Phase5Infra | [5A 与 5B 离线检查](../../docs/phase5-ios.md)，覆盖模块依赖、启动选项、系统证据、窗口唤回和音视频日志。 |
| Quick | T0 IPA 启动选项，需已有 Python 虚拟环境。 |
| Kernel | T1 Mach-O、Mach、VM、BSD、缓存及路径。 |
| Framework | T2 原版系统库与持久化，需系统目录及客体构建。 |
| Applications | T4 完整 Aidoku 回归、Aidoku/UTM Remote 并行强退，以及 Calculator 的 Win32 鼠标运算和重启历史。使用 `-AidokuIpa`、`-UtmIpa`、`-CalculatorIpa` 提供各自的固定版本。 |
| Services | T5 Foundation 自动重连、多服务授权、Hybrid 原版通知服务登记、并行独立剪贴板、临时 SecItem 和离线 trustd。各用例需对应的本地资产，WSM 会话用例要求 x64。 |
| Performance | T6 默认三轮 Aidoku 首帧，并保留原始指标。窗口交互需要运行下文的专用基准。 |
| SystemBoot | T8 验证客体 PID 1、启动授权、关键退出、独立可写数据卷、嵌套 PID、会话进程上限、exec 替换及父进程签名查询、注册共享内存、Jetsam 配置和 coalition 成员关系。x64 另执行私有 WSM bootstrap 继承探针。传入 `-BootSysroot` 后，额外用该完整固件根复测原版 launchd 启动检查点。 |
| Platform | T7 双架构 PE 和当前机器适用的运行测试。x64 上只验证 ARM64 的 PE 架构。 |
| Full | 上述所有套件。它是现有回归的集合，iNT 0.5 对照 [验收状态](IMPLEMENTATION_STATUS.md)逐项核对。 |

在包含 `/usr/sbin/notifyd` 的 iOS 27.3 固件上，可单独验收 Hybrid 登记。用 `tests/notify.py` 构建原版 libnotify 的调用探针。默认位置为 `build/notify/Bundle/notify`，可通过 `-NotifyProbe` 指定其他位置。测试在禁网的独立 WSM 目录中启动固件原版程序，核对组外拒绝、授权客体的公开查找、原版服务登记、请求入队和退出回收。

```powershell
./test.ps1 -Suite Services -Case notifyd-registration -Sysroot $systemRoot -NotifyProbe $notifyProbe
./test.ps1 -Suite Services -Case notifyd-revoke -Sysroot $systemRoot -NotifyProbe $notifyProbe
./test.ps1 -Suite Services -Case notifyd-roundtrip -Sysroot $systemRoot -NotifyProbe $notifyProbe
```

`notifyd-revoke` 在原版 notifyd 冷启动期间，确认 libnotify 正在等待同步回复后撤销调用方授权。验收要求客体收到 Mach send-once 通知、libnotify 返回服务不可用，以及原版工作进程被回收。

`notifyd-roundtrip` 按需单独执行。该用例要求两个授权探针通过同一个原版工作进程写入并读回状态，监听方实际收到通知。独立应用目录向事件发布器提供初始空订阅列表。缺少业务回复或投递时，测试返回失败。

给 Platform 套件传入 `-PortableZip` 时，额外核验 ZIP 中每个文件的 SHA-256 和原生组件 PE 架构。在匹配架构的机器上同时提供 `-Sysroot`，会将本地 TapLamp IPA 传给隔离桌面上的解包版 Manager，确认该应用实际进入临时应用库。然后用包内 Python 启动同一个安装并核对首帧。运行验证需要 `build/TapLamp.ipa`，子进程的 PATH 仅含 Windows System32。

`$bootRoot` 指向包含原版 `/sbin/launchd`、`/usr/lib/dyld` 和启动所需系统服务的完整只读固件目录。x64 的原版启动回归使用已有 WSM 桥，关闭来宾网络，在本次总报告的 `original-boot/var` 创建可写卷。`original-boot/boot.json` 记录实际宿主摘要、固件 launchd UUID、预算、进程退出码和早期检查点结果。原始输出保存在同目录。只跑原版启动时，可直接调用 `tests/userspace.py` 并传入 `--evidence-dir`、`--timeout-ms 180000` 和 `--instruction-limit 1500000000`。完整桌面启动另由实际服务与图形会话的证据验收。

默认 System Mode 进程预算为 9，包含 PID 1。测试较大进程树时可给统一入口传入 `-BootProcessLimit 16`，或给原版启动探针和宿主传入 `--boot-process-limit 16`。Phase 5A 采集和宿主支持 2 到 224。预算减去 PID 1 后成为 Windows Job 的并发进程上限，客体父子进程通过 `kern.maxproc` 读取同一会话预算。报告的 `bootProcessLimit` 记录是否显式给了上限。[Windows Job 进程上限](https://learn.microsoft.com/windows/win32/api/winnt/ns-winnt-jobobject_basic_limit_information)

使用 `--evidence-dir` 时，`boot.json` 的 `observedMilestones` 按实际检查顺序保留已完成检查点。`spawnDiagnostics` 按已记录的拒绝原因、扩展编号和子进程表饱和比例列出计数，可随原始日志比较不同引导设置。每个计数对应一次日志事件，常驻服务的就绪状态需另有客体验收证据。

构建剪贴板探针后，运行 `./build/clipboard.exe --isolated-logon` 可在标准权限下要求通过真实 Win32 剪贴板往返。该模式使用新的临时登录会话和非交互窗口站，校验这些对象后才访问其剪贴板。创建失败时返回错误。它覆盖 Unicode 文本、换行转换、数据大小限制和剪贴板版本变化。应用前台焦点和键盘快捷键需要独立的交互桌面验收。[Windows 窗口站](https://learn.microsoft.com/windows/win32/winstation/window-station-and-desktop-creation)

查看真实窗口交互时，将下列基准跑在测试脚本创建的独立 Windows 桌面上，保留每轮数据，并分别看客体提交和宿主重绘。不同运行时、应用版本、显示尺寸或缓存条件的样本应分别报告。

```powershell
.venv/Scripts/python.exe -B tests/aidoku_benchmark.py .cache/sysroot .cache/aidoku-local/Aidoku-v0.9-4.ipa --window-settings --scroll --reactivate --repeat 3
```

运行连续两小时验收时，在同一隔离窗口每 10 分钟切换一次 Library 和 Settings，核对选中标签并记录进程提交内存、峰值、句柄数量及画面摘要。最后从窗口正常关闭应用。输出中的 `aidoku-stability` 行可按 JSON 读取。

```powershell
.venv/Scripts/python.exe -B tests/aidoku_benchmark.py .cache/sysroot .cache/aidoku-local/Aidoku-v0.9-4.ipa --window-settings --stability-seconds 7200 *> build/aidoku-stability.log
```

单独复测两款真实应用同桌面运行和强退后存活，可运行 `.venv/Scripts/python.exe -B tests/parallel_apps.py .cache/sysroot <Aidoku IPA> <UTM Remote IPA>`。测试临时安装两个固定公开版本，关闭网络，检查两个窗口的进程身份，在强退 UTM Remote 后验证 Aidoku 设置页并正常关闭。

T3 图形正确性可用 `tests/firmware.py`、`tests/lifecycle.py` 和 `tests/board.py` 按改动选择用例。系统启动、文件隔离和应用数据修改应使用临时目录及现有安全回归。输出保留在本地，固件、IPA 或应用私有数据不进入 Git。

### iOS 5A 进程证据

The optional model labels are recorded as hostModelLabel and guestModelLabel in phase5a.json. Omitted labels are null. Run this setup before either example. Use the device, board and build from the IPSW used to prepare the system root.

```powershell
$machine = Get-CimInstance Win32_ComputerSystem
$hostModel = "$($machine.Manufacturer) $($machine.Model)"
$guestModel = Read-Host 'Guest device, board and iOS build'
```

在 WSApple 根目录用 `./build.ps1 -Target iNT -Bridge` 配套构建 x64 宿主和私有桥。`$bootRoot` 应包含 SpringBoard、backboardd、原始 launchd.plist、账户和组文件及配套系统服务。每次使用固件目录外的新输出目录。

#### 窗口与 GPU

在根目录执行 `./build.ps1 -Target iNT -Bridge -SystemGpu` 构建带系统 Metal 插件的宿主。未指定 `WSM_REIMS_DLL` 时，构建会将已生成的 `wsm/target/wsm-vgpu/release/wsm_reims.dll` 放到宿主旁。窗口启动时优先使用 `WSM_REIMS_DLL` 指定的绝对路径，再查找宿主同目录的 `wsm_reims.dll`。独立应用和无窗口模式仍需显式配置 GPU。

在采集日志中查看 `system-gpu adapter=` 和 `scanout=1`。进程预算超过 64 的窗口还会检查 `boot-gpu-probe clear=1`。桥接、插件或探测失败时记录原因并使用 CPU。GPU 探测成功只证明清屏和读回可用。确认真实送显还要检查合成器的 `system-scanout` 和对应的 `system-paint`。

#### iDroid 服务配置

从根目录离线生成本机固件的服务清单。此命令不启动客体，输出目录必须是新路径。

```powershell
./iNT/.venv/Scripts/python.exe -B iNT/tests/idroid_services.py $bootRoot --output ./build/ios-service-plan
```

规则来自 [iDroid f8799cc](../third_party/idroid/README.md)。`idroid-services.json` 列出每组标签、固件未包含的标签和任务条数。`idroid-jobs.plist` 是便于检查的独立任务字典。`idroid-services.tsv` 是宿主读取的启动策略。原有固件和独立签名保持不变。

| 本机 24C69 的 738 条任务定义 | 条数 | 处理方式 |
| --- | ---: | --- |
| 核心服务 | 38 | 保留固件配置，包括 SpringBoard、runningboardd、lsd 等 |
| chronod | 1 | 保留原有启动触发 |
| remindd、mobiletimerd | 2 | 保留 RunAtLoad，去掉 KeepAlive 和 LaunchEvents |
| 按需处理 | 534 | 保留 Mach 服务，移除主动触发，weatherd 和 osanalyticshelper 保留 LaunchEvents |
| 移除 | 163 | 清单有 163 个独立标签，命中 161 个，两个标签各有两条记录 |

日常启动默认使用 iDroid。给 `./wsapple.ps1 ios --boot` 追加 `--sysroot $bootRoot --system-data $idroidData --boot-process-limit 192`。首次使用新路径或空目录，后续只能复用已标记的独立卷。192 仅为该设备的测试预算。

iDroid 默认跳过 Setup，关闭客体锁屏，由 SpringBoard 直接进入主屏幕。准备器在独立数据卷写入 `com.apple.purplebuddy.plist` 的完成标记和 `ForceNoBuddy`，在 `Managed Preferences/mobile/com.apple.springboard.plist` 设置 `SBDontLockEver`。日常入口会同步这些标记，保留已有语言、地区和迁移记录。新卷默认使用 `en-US` 和 `en_US`。这些设置不影响 Windows 锁屏。

Phase 5A 新卷也默认使用 iDroid 和 `skip-setup`。报告中的 `preparedIdroidHome` 和 `preparedSkipSetup` 表示本次已准备偏好，实际显示仍需查看窗口。完整设置向导使用独立新卷和 `--service-profile full --boot-mode manual`。单独指定 `--boot-mode manual` 会保留 iDroid 的精简服务，仅用于诊断。完整服务验收可在 `./test.ps1 -Suite Phase5A-iOS` 采集时指定 `-ServiceProfile full`。精简配置不参与完整服务验收。显式的 `--disable-missing-jobs` 仍使用独立诊断清单，不能与显式的 `--service-profile idroid` 混用。

新卷在 `iUWP/ios-boot-mode` 记录选择。日常入口复用 `manual` 或 `diagnostic-home` 卷时保留原有向导和锁屏状态。旧版已标记 iDroid 卷缺少模式文件时，日常入口继续按默认主屏配置同步。日常入口也会恢复缺失的服务覆盖项，清理上游已重新启用的旧禁用项。`--boot-mode reuse-data` 仅检查原有配置，不补写。报告的 `idroidVolumeMode` 是创建时的模式，历史卷可能为 `null`。`idroidSetupFlags` 列出启动前实际存在的布尔值，空字典表示没有读到这些标记。

iDroid 在托管全局偏好中补齐 `CAEnableDeepFramebuffer=false` 和 `com.apple.arkit.planeEstimation.mlOnANEDevices=false`，保留已有选择。托管 `com.apple.coreanimation.plist` 设置 `CAEnableMedina=false`。默认主屏模式还会清理旧版强制纯色时钟和灵动岛填充选项。新卷准备容器、缓存、日志和空的 `keybags/persona.kb` 用户清单，保留已有 persona。固件提供 UTC 数据且客体尚未设置本地时区时，会话用虚拟链接提供 UTC。不会在 Windows 创建符号链接。

**Windows 注册流程**　原版加载器校验原始清单和独立签名。iDroid 准备器生成 `iNT-iPhone-2` 策略，按字典完整路径和 Label 记录删除项。新策略需要重新构建宿主。旧版 `iNT-iPhone-1` 文件仍可用，只执行启动限制。完整服务配置不安装注册策略。

- 仅在通过身份检查的 PID 1 中启用。翻译执行器核对 24C69 的 launchd UUID、取得 `LaunchDaemons` 字典的位置及四个 libxpc 导入入口。原版 launchd 完成解码并持有字典后，先核对全部目标定义、标签和键，再通过[客体 XPC 字典接口](https://developer.apple.com/documentation/xpc/xpc_dictionary_set_value(_:_:_:))删除并逐项回读。原始清单、签名和代码保持不变。
- 删除禁用任务及按需任务的主动触发。只对 `com.apple.spaceattributiond` 移除 `_LimitLoadToDeviceTree`，只对 `com.apple.fitcore` 去掉 `MachServices/com.apple.aps.seymour`，保留其余端点。24C69 预期修改 523 条定义，其中整项移除 163 条。保留 575 条定义，实际启动数由 launchd 决定。
- `servicePlan.registrationPlan` 是准备器计划。`serviceRegistration.status` 为 `applied` 才表示执行器已回读确认，`ready` 仅表示找到匹配位置，`unobserved` 表示缺少运行证据。`hardwareRejectedServices` 记录 launchd 导入时明确返回错误 138 的服务和第一条日志行号。
- 版本不支持（`unsupported`）或写入前核对失败（`mismatch`）时保留原字典，沿用 `posix_spawn` 限制。旧路径只延后能确认的主动触发，受监视端口有消息时放行，按标签计入 `servicePolicyDemand`。注册成功后关闭这项延后，保留禁用项拦截。若删除后回读仍有该键，停止本轮，避免部分配置被发布。

`iNT/build.ps1 -Test` 中的 x64 注册夹具使用模拟 XPC 返回值。单独运行 `iNT/build/x64/unicorn_launchd.exe <策略.tsv> <固件目录>/sbin/launchd` 可离线检查该版本的调用位置并输出删除明细，不启动 iOS。

检查 `phase5a.json` 中的 `servicePolicyActivations`。值为 `24C69` 表示匹配到已支持的布局，`unsupported` 表示只执行禁用清单。按服务查看 `servicePolicyRemoved`（拒绝）、`servicePolicyDeferred`（延后）和 `servicePolicyUnresolved`（原因未确定而放行）。这些字段按请求计数，同一服务可能重复请求。`ignoredServiceOverrides` 记录 launchd 忽略的禁用覆盖。

精简配置自动启用 `--idle-exit`。PID 1 依照进程数、空闲时长和内存压力分配退出请求。Worker 在等待点复核忙闲、消息、角色及断言，退出后仍由父进程 wait4 回收。查看 `idleExitRequests` 和 `idleExitReaps` 区分退出请求和实际回收。

#### 完整服务采集

使用 `--service-profile full` 和 `--display` 时，Phase 5A 和 `wsapple.ps1` 会在新卷上设置 `CAEnableDeepFramebuffer=false`，让系统合成器使用显示桥支持的 BGRA8。直接启动器还会准备日志和用户目录。此设置不跳过设置向导，也不安装精简服务策略。已有卷保持原样。如果旧卷反复申请 `b3a8`（像素格式 1647534392）失败，请用独立新卷复测。F9 可在首帧前正常熄屏后请求唤醒，空白清层和按键事件都不计作首帧。

```powershell
./iNT/.venv/Scripts/python.exe -B iNT/tests/phase5a.py $bootRoot --host iNT/build/iuwp.exe `
    --host-model $hostModel --guest-model $guestModel `
    --evidence-dir build/ios-5a --boot-process-limit 64 --display 393x852@3 `
    --prepare-log-dirs --prepare-user-dirs --timeout-ms 225000 --instruction-limit 2500000000
```

要复测 24C69 的 D27AP 触摸路径，在具备该版系统文件和 `tools/firmware/phase5a.paths` 所列资源的本地系统根上运行以下诊断。此命令会停用缺少可执行文件的作业并调慢客体时钟。另用上面的默认时钟保留未筛选的启动记录。

```powershell
$evidence = Join-Path 'build' ('ios-5a-window-' + (Get-Date -Format yyyyMMdd-HHmmss))
./iNT/.venv/Scripts/python.exe -B iNT/tests/phase5a.py $bootRoot --host iNT/build/iuwp.exe `
    --host-model $hostModel --guest-model $guestModel `
    --evidence-dir $evidence --boot-process-limit 64 --display 390x844@3 `
    --prepare-log-dirs --prepare-user-dirs --disable-missing-jobs --boot-clock-divisor 4 `
    --timeout-ms 1800000 --instruction-limit 12500000000 --window --capture-window-frame
```

`--prepare-user-dirs` 在新数据卷上预建空目录，包括各服务创建临时文件所需的 `/var/tmp`。报告列出创建的目录，并记录宿主及同目录下已有的 `iuwp_phase3.dll`、`phase3-sessiond.exe` 的 SHA-256，便于核对运行时版本。

核对显示时，区分素材倍率、显示点尺寸和送显像素数。D27AP 的 `/product` 提供原版素材属性。纵向 `390x844@3` 和 `393x852@3` 两档的 `/chosen/display-scale` 为 3，选择器 28 返回 460。检查 MobileGestaltHelper 的 `chosen-rpc=2889 property=display-scale`、`panel-method=28` 和 SpringBoard 的 `product-rpc=2889 property=artwork-scale-factor` 是否成功。再独立核对 FrontBoard 的实际点尺寸和 backboardd 的像素尺寸。

`phase5a.json` 按 launchd UUID、启动记录、子进程 PID、受信镜像和对应的 dyld 注册定位原始行。代理更换镜像还必须推进审计版本。若提取的系统根不完整，可另建目录加 `--disable-missing-jobs`，只在新数据卷停用绝对路径缺失的任务。报告附清单，这会改变依赖和时序。单独核对未筛选的结果。超出预算或客体异常会保留证据并返回失败。镜像进入、服务可用、首帧及输入必须分别验证。

诊断跨架构翻译耗时造成的启动超时时，可在新的证据目录加 `--boot-clock-divisor 4`。每经过 4 秒宿主时间，客体经过 1 秒。范围 1 到 64，默认 1。仅允许在 `--boot` 中使用，倍率超过 1 时要求 `--network off`。报告记录 `bootClockDivisor`。启动进程和工作进程共享时钟起点及倍率，Mach 计时器、客体等待、日历读数和输入事件时间戳使用同一时间比例。文件元数据保留磁盘记录的时间。宿主运行预算、窗口按键判定和关闭超时仍按实际时间计算。比较时保留默认倍率的基线，单独记录慢速时钟下的结果。

已核验的目标进程在 `services.*.attempts[].milestones` 中记录二进制设备通知注册、HID 请求与回复、显示请求的物理日志行，以及异常停止时可见的客体调用栈。常规请求每类最多保留 16 项，QuartzCore 远程上下文最多保留 64 项。应按同一 PID 和端口对照原始日志。HID 连接成功并不能验证触摸事件，显示请求的 `waiting` 也不能验证首帧。

应用的 `applications.*.attempts[].backboardd` 在单个客户端端口和服务端端口可配对时记录 `quartzCore9c42` 的发送、接收行号及字节数。队列满时，以实际重发成功的行为准，另核对等待线程的恢复。若两端还记录了后续注销，会附上 `quartzCore9d0b`。多端口、无法解析的混杂消息或超过 128 次提交时可能省略该字段。收发成功只反映进程间通讯。

另查 `applications.*.attempts[].backboardd.quartzCoreSync`。24C69 的 Setup 用 68 字节 `0x9d09` 传递一次性回复权，随后单独等待 36 字节的 `sync`。报告逐次列出请求发出、开始等待、backboardd 收件与回信、原线程收件的行号。两次收件的审计信息必须分别与发送进程匹配，端口名只在各自进程内比对。等待期间其他线程可以运行。遇到并发请求、等待被替换、端口重复或回信不完整时不生成这组数据。该项独立于整组 `0x9c42`，二者都不能单独证明图层可见。

在 24C69 上，`iconStateSaves` 标出 SpringBoard 首次通过临时文件完整写入、同步并原子替换图标布局的日志行。每种文件另记最后一次匹配的替换行和长度。采集器仅识别实测的连续保存序列及 1 MiB 以内的二进制 plist。若本轮最终文件大小吻合，且“设置”标识在页面列表中直接出现一次，`preferencesInFinalIconState` 会记录从零开始的页号和列表索引。小组件也占列表项。预期布局 `DesiredIconState.plist` 和实际保存的 `IconState.plist` 分开记录，均不能据此推算触摸位置或证明画面已显示。

指定 `--display` 后，采集器会请求 `--boot --frame <新目录>/panel.bmp`。仅原版 backboardd 通过 IOMobileFramebuffer 提交的全屏单层 BGRA 表面能产生这张图。采集器核对进程及审计版本、交换令牌、表面编号、像素尺寸和提交序号，同时检查 BMP 的完整性与 RGB 变化。`panelOutput.verified` 只说明显示路径交付了非纯色图像。还要查看图像和输入记录，才能判定主屏、应用切换及交互。若没有面板提交，不会生成占位图或覆盖已有文件。

在上面的采集命令中添加 `--window` 并换用新的证据目录，可以在窗口中观察系统面板。直接运行宿主时，将 `--frame` 和文件名替换为 `--window`。两种模式都要求指定 `--display`。窗口模式向通过身份校验的 backboardd 提供虚拟触摸屏。原版 HID 插件须先匹配服务并订阅通知，窗口还须已绘制当前进程的画面且处于前台并拥有焦点，才会转发主触点或鼠标左键。切换显示进程或重新订阅会清空先前的输入。截帧模式不开启该设备。

单独诊断客体触摸时，采集器用 `--display 390x844@3 --boot-touch-test`；宿主对应 `--boot --network off --display 390x844@3 --boot-touch-test <新目录>`，不能同时指定 `--window` 或 `--frame`。宿主在证据目录下新建 `touch`，按从 1 开始的连续编号读取空的普通文件名。请逐条创建，等待日志结果后再发下一条。请求即使被拒绝也会消耗编号，文件保留。不要把请求目录放进客体可写卷。

- 看到 `system-scanout` 后创建 `1.snap.req`，查看 `1.bmp` 及 `test-panel` 的进程、版本、帧号和订阅代号。只取最近读到的一帧，不保证连续。
- 确认是欢迎页后，可创建 `2.up.1.req` 从底部上滑。末尾的 1 指快照编号。上滑允许同一订阅内的动画重绘，触点按客体时钟分六次发送。
- 转场完成后以 `3.snap.req` 再取图，使用 `4.tap.3.X.Y.req` 点按图中确认的位置。X、Y 是从零开始的原图像素坐标。点按要求当前像素与快照完全相同，按住至少 80 毫秒客体时间。
- 快照只供一次手势使用，有效期 60 秒宿主时间。订阅须稳定至少 350 毫秒客体时间；换进程、撤层或退订后须重新取图。手势开始时检查当前帧号，采样间隔超过 350 毫秒客体时间则取消。用下一个编号的 `N.stop.req` 结束诊断并等待报告。

诊断不会启动桌面或侧键设备。核对父进程的 `test-hid`、对应 backboardd 的触点和队列日志以及前后截图。设备内部沿用 `window-hid contact` 等日志名，不能推导出宿主窗口绘制。采集器单独标记 `bootTouchTest`，诊断截图不计入窗口、首帧、主屏或交互验收。

系统窗口有焦点且屏幕已点亮时，单独短按 F8（宿主时间不超过一秒）可以从底部中央向上滑动。按客体时间计算，画面和触摸订阅须已稳定至少 350 毫秒，距离上个触点样本须超过 350 毫秒。已有触点或积压输入会阻止新手势。

虚拟触摸屏分六次轮询发送按下、四次移动和抬起。按客体时间计算，每次实际发送后至少等待 240 毫秒，给界面留出逐次处理移动的时间，完整手势至少持续 1.2 秒。轮询迟到时后续样本顺延。换算成宿主时间，使用 `--boot-clock-divisor 4` 时，等待画面稳定和完成手势分别至少需要 1.4 和 4.8 秒，倍率为 12 时分别为 4.2 和 14.4 秒。

面板暂时忙时保留计划。首次发送前从安排手势时开始计时，之后每次发送都会重新计时。若窗口失焦或计时超过 350 毫秒客体时间，尚未开始的手势作废，已按下的触点在原订阅上取消。退订或订阅变化会丢弃旧计划。先检查主进程的 `window-hid swipe-up`，它表示已安排上滑。再检查 backboardd 的 `window-hid queue-wake` 和 `queue-drained`，最后观察客体画面。快捷键不会直接启动应用或改变锁定状态。

窗口报告的 `windowSwipes` 最多记录 16 次 F8。每项给出宿主受理时已经绘制的帧序号、按键所在行和同一 backboardd 的送显行。已注册触摸队列的 `windowHidQueueWake[].firstScanoutAfterDrain` 单独记录读空后的首个面板提交。读空前的新帧不计，遇到另一条队列通知、撤层、面板电源变化或重新注册会中断等待。两项都要求首帧绘制已经核实，且送显进程、版本、尺寸及递增的序号一致。

在已核实的 backboardd 注册触摸队列后，报告的 `milestones.windowHidContacts` 最多保存前 64 个入队样本。阶段 1、2、3、4 分别表示按下、移动、抬起、取消。按客体时钟计算，`intervalMs` 为距上次样本的间隔（首次为 0），`lagMs` 为采样至入队的延迟，均向下取整。记录不含坐标、触点编号或输入内容。一次唤醒可包含多个样本，入队不能证明系统识别了手势。

stockflow-084347 的 F8 在第 4、18、67 帧受理，三次触摸队列读空后分别提交第 6、20、68 帧。第 5 和第 19 帧在读空前已经提交。宿主和设备日志没有共同的手势编号，鼠标输入也能唤醒队列，动画同样会导致送显。这两组记录不能逐项认定为同一次操作，也无法证明系统接受了手势或切换了页面。

首次触摸时，SpringBoard 应能查询 `hw.targettype` 并打开 `/System/Library/EventTimingProfiles/D27.Touch.plist`。这个属性的值为 `D27`，与返回 `D27AP` 的 `hw.target` 分开。检查同一 PID 后续是否出现 `stop pc=` 或 `system child:`，并观察点亮后的触摸。进程仍在运行和读取触摸配置都不足以确认页面切换。

在已绘制当前系统画面且有焦点的前台窗口中，单独短按 F9（按下到释放不超过一秒）会向虚拟侧边键发送一次按下和释放。系统熄屏后须等最后一次清层已绘制且同一显示连接完成关屏。单纯撤层不会启用唤醒，熄屏期间不转发触摸。切换焦点、窗口尺寸、显示进程或订阅会取消未完成的按键。该设备只提供 Consumer Power，不转发键盘文字或改变 Windows 电源状态。

核对父进程的 `window-power short-press` 和 backboardd 的 `window-power queue-wake`、同端口的 `queue-drained`。确认唤醒还需看到关屏后新的 `panel-power=1`、面板提交与窗口画面。侧边键是迭代器的第二项，`windowPowerSetup` 通过该设备的打开请求、连接、映射和通知注册核对，不借用触屏的匹配记录。`windowPowerQueueWake` 只记录已注册侧键的队列通知，`panelPower` 记录虚拟面板接受的开关请求。侧边键通知不计入触摸证据。

窗口采集报告将 `window` 设为真，不生成 `panelOutput`。已核验的 backboardd 在 `milestones.windowHidSetup` 中保留同一设备和连接完成的最长连续步骤。下列字段的值是 `workers/<pid>.stderr.log` 中从 1 开始的物理行号。

| 字段 | 该行可确认的动作 |
| --- | --- |
| `deviceLine` | 当前版本的 backboardd 获得窗口设备 |
| `match2884Line` | 匹配迭代器返回该设备 |
| `open2862Line` | 打开该设备的 IOKit 连接 |
| `map2863Line` | 映射同一连接的队列 |
| `queueRegistered2867Line` | 以非空端口注册通知 |

窗口模式用 `windowPaint` 单独记录第一次含不同 RGB 像素的绘制。Win32 窗口须处于可见、非最小化状态，绘制区域与显示区域相交并成功完成绘制。父进程的 `system-paint` 和已核验 backboardd 的 `system-scanout` 需要具有相同的 PID、版本、交换令牌、表面、尺寸和帧序号。报告仅保存这些字段和行号。即使匹配成功，仍须观察画面是否为主屏并核对应用切换。

在 `--window` 后加 `--capture-window-frame` 可同时保存面板送给窗口的首个含不同 RGB 像素的帧。此时启动器向宿主传入 `--boot --window --frame <新文件>`。位图保存在证据目录的 `panel.bmp`，仅限本地核查。采集器校验位图格式、尺寸、颜色差异和三份记录的帧标记，全部匹配时才将 `firstFrame` 标为 `verified`。若窗口跳过了被保存的帧，仍能单独检查 `windowPaint`，不能用其他帧的位图证明那次绘制。

设备尚未匹配时没有 `windowHidSetup`。队列唤醒单列在 `milestones.windowHidQueueWake`，最多保留前 16 个通知行号，没有通知时该字段缺省。`window-hid queue-wake` 表示输入进入了设备队列并触发通知。若客体随后将读指针推进到宿主发布的尾部，采集器将同一通知端口对应的 `window-hid queue-drained` 行号记为 `drainedLine`。这只能确认设备队列读空，还需核对 SpringBoard 的响应、画面变化和应用前后台状态。应用专用的 `--tap` 或 `--swipe` 回放不适用于系统启动。

SpringBoard 的 `milestones.ioHidQueue` 和可选的 `ioHidQueue144KiB` 分别记录 24C69 的 32 KiB 和 144 KiB 进程间事件队列。两条队列各用独立控制端口，创建顺序及大小须在两端一致。请求 `0x1117f`、backboardd 创建共享条目、回复 `0x111e3` 和原等待线程恢复必须能按两端的进程与镜像版本配对。同一 backboardd 可服务多次 SpringBoard 启动。仅在双方端口和顺序都对应时，才补充启动 `0x11180` 和停止 `0x11181` 的行号。此处记录控制消息，实际输入响应需另行确认。

冷启动时可先查 SpringBoard 请求 `0x9d5b`、backboardd 创建只读内存条目并回复 `0x9dbf`、SpringBoard 映射成功的三段记录。若遇到 `instructions_left=0`，单独提高超时无效。可在新目录用 `--timeout-ms 830000 --instruction-limit 6500000000` 重测，并核实系统根包含 `System/Library/Fonts/Core` 的完整顶层文件。

在 24C69 上，SpringBoardHome 创建本地化分区索引时依赖 `System/Library/PrivateFrameworks/UIKitCore.framework/en.lproj/UITableViewLocalizedSectionIndex.plist`。若主线程在 `UILocalizedIndexedCollation.m` 第 61 行断言失败，检查这个目录的访问结果和原版 plist 的 `UICollationKey`。同版固件的英文索引有 27 个分区标题。

主屏首次布局还会请求 `com.apple.Spotlight` 的场景。若 FrontBoardServices 在 `identityForProcessIdentity:` 收到空参数，先核对 `Applications/Spotlight.app` 的原始清单及可执行文件，并用新数据目录重建 LaunchServices 索引。`services["com.apple.lsd"].attempts` 各次启动下的 `applicationOpens` 记录 mobile 域 lsd 成功打开 Setup、InputUI、Spotlight、Preferences 清单和程序的首个行号。若观察到该进程成功替换 24C69 的 LaunchServices 缓存，`applicationCacheMarkers` 列出 `main` 和 `systemDataOnly` 各自替换的行号，以及最终文件内同时含有相应长度前缀路径和应用标识的应用。只检查 1 MiB 内的单链接常规文件。字符串共存并不证明应用登记完成或已启动。

空白数据卷可能进入首次设置。检查 `com.apple.purplebuddy.budd` 镜像和 dyld 记录，并核对 SetupAssistantSupportUI.framework 的字体及 Hello、HelloText、Welcome 子目录。固件提取命令只复制所列目录的顶层文件，遗漏子目录会使原版欢迎页缺少动画资源。保持原始首次设置状态，分开记录欢迎页、锁屏和主屏。

配置服务另查 `services["com.apple.managedconfiguration.profiled"]`。核对 xpcproxy 换入同版 `/usr/libexec/profiled`、读取 ManagedConfiguration.framework 中的 `defaultRestrictions.plist` 及查询者收到的回复。服务启动不代表设置流程已经完成。

若创建锁屏提示时出现 `CALayerInvalidGeometry`，检查 PassKitUIFoundation.framework 中的 `Payment_glyph*.caar` 是否可读。若 RunningBoard 报告找不到域属性，核对 `/System/Library/LifecyclePolicy/domains.plist` 和同级 `DomainAttributes/com.apple.frontboard.plist` 是否来自同版固件，并检查 runningboardd 的打开记录。单独提取 RunningBoard 目录不包含这两份策略。

预热键盘时还会读取 TextInput.framework 的 `Keyboard-default.plist`、TextInputUI.framework 的 `KBLayouts_iPhone.dat` 和 `KBLayouts_Dynamic.dat`。若回车键标题为空，检查这些资源以及 `/System/Library/TextInput` 下的英语和多语种键盘包。iOS 系统窗口不会把宿主键盘文字传给这些组件。

SpringBoard 的 `milestones.quartzCore9d0a` 记录创建远程上下文时的无效权限错误行或发送行。各进程内的端口名独立分配。只有发送和接收两端的 PID、审计版本、消息格式、顺序和等待线程都匹配时，报告才会附上 `receive9d6eLine`、`resumeLine` 以及 backboardd 对应的行号。此项按 24C69 已见的请求格式采集。向量形式的请求还要匹配两端的 40 字节辅助数据长度，报告用 `auxBytes` 标明。缺少匹配记录时要查看原始日志，往返成功也需要另行验证图层提交。

SpringBoard 也会发出 92 字节的同步 `0x9c42`，在消息头指定一次性回复端口。另查 backboardd 发出的 28 字节同编号回复和 SpringBoard 对应线程的恢复。24C69 的回信可带空的 MOVE_SEND 字段。若日志含 `1c00131112` 和 `kr=10000010`，先核实本次使用的宿主、桥库和会话进程是否都已更新。跨进程共享的线性 `w30r` 表面用于图层合成，最终送显仍要求 BGRA。

原版首次设置提示需要图层数据实际到达 backboardd。若 `memory-entry` 成功而 `ipc=send` 的 `0x9c45` 或 `0x9c42` 返回 `1000000c`，核对只读文件映射的传递。在 fileflow-074045 中，SpringBoard 第 66185、82178、90091 行的三次发送成功，backboardd 第 65590、101097、106755 行的接收记录分别包含 65536、294912、65536 字节的内存项。每个被传输的内存项或表面使私有描述符增加 4 字节，收发记录中的消息总长可能不同。

该轮背板进程第 124676 行与宿主第 59249、59252 行对应同一次 1170 × 2532 的第 3 帧提交、截帧和窗口绘制。原版窗口可见 “Swipe up to open”、手势条和信息按钮。两次上滑的触摸队列已读空，尚未观察到语言选择页、主屏和“设置”切换。将欢迎页和通过首次设置后的主屏分开记录。

在 24C69 上，backboardd 接收 SpringBoard 消息后会注册 `EVFILT_PROC` 的 `NOTE_EXIT`。例如 watchflow-081915 的 SpringBoard 为 PID 16，backboardd 日志中对应 `id=10 filter=-5`（十六进制 PID）。若此时收到 `err=3`，原版服务可能按进程已退出清除系统手势流。只读监听需要已发布镜像、匹配的 UID/GID 和实际收到的对端消息。不能由正文中的 PID 或转交的任务名称建立。观察者只能等待真正的退出，无权读取同级进程的退出码。

该轮正常上滑后，欢迎层消失并出现要求重启后输入密码的原版界面。自动熄屏后测试 F9，第 233378 行面板开启，第 253871 行提交第 86 帧，随后再次清层熄屏。未核实唤醒画面，也未进入首次设置语言页、主屏或“设置”。检查此类启动时保留原版认证流程，不在聊天、跟踪或报告里记录输入内容。

`services["com.apple.mobile.keybagd"].directLaunches` 记录 launchd 直接启动、未匹配作业标签的 root 镜像。只列出 PID、版本、启动与 dyld 行号，以及有明确记录时的退出码和行号。它和 `attempts` 下的用户域作业分开。stockflow-084347 中，前者的 PID 6 以 71 退出，用户域的 PID 12 仍可完成镜像登记。分别检查原版 `keybagd`、`applekeystored` 和 MobileKeyBag、AppleKeyStore 的框架资源。仅有作业和镜像登记不足以证明数据保护服务已初始化。

在没有 IOAcceleratorES 的虚拟设备上，24C69 的 QuartzCore 曾在 backboardd 中重试 300 次，每次等待 100 毫秒。过去返回成功的空迭代器，30 秒客体等待在时钟除数 12 下约为 6 分钟宿主时间。现在仅对持有送显能力且面板可用的进程，按单一 IOProviderClass 枚举 IOAcceleratorES 时返回 `kIOReturnUnsupported`。用 `trust_ports.exe` 核对匹配范围，复测时确认不再出现连续 300 次查询和 `__semwait_signal`，并确认后续原版显示提交仍然成功。

按宿主墙钟从启动进程计至首次有效面板绘制，另记首次可交互时间。比较时固定固件、数据卷初始状态、显示参数、时钟除数及跟踪开关。诊断日志的 `system-scanout` 仅表示客体送帧，不代表窗口已经绘制或可以交互。三分钟目标需由真实冷启动验证。

在 24C69 上，CoreBrightness 会在 backboardd 中查找内置屏的背光服务。采集器在已核验进程的 `milestones.backlightReads` 下按顺序记录同一服务成功返回的属性，`parametersLine` 对应亮度范围，`calibrationLine` 对应面板校准值，`curveLine` 对应亮度曲线。缺少后续读取时仅保留已完成的步骤。三次读取都完成后，仍需检查原版显示模式切换回调和 SpringBoard 是否继续运行。虚拟面板提供的数值只用于来宾显示模型，不控制 Windows 显示器。

应用启动证据单列在 `applications[应用标识].attempts` 中。失败时记录原始启动行、错误码及可识别的拒绝原因，另列动态 UIKit 作业的 `launchdFailures`。同一应用可同时出现多个作业，不能按日志相邻关系配对。可信启动记录要求同一 PID 的唯一成功创建、匹配的 launchd 作业、平台映像、移动用户身份和 dyld 登记。即使 `imageVerified` 为真，仍要分别检查进程是否留存、画面及交互。

若能把 SpringBoard 的请求、RunningBoard 的接收与回信、SpringBoard 的收件及应用首次直接通信匹配到同一组进程，应用启动尝试会附带 `firstTaskNameReply`。其中 `springBoardLine` 和 `firstAppAuditLine` 都是 SpringBoard 工作进程日志的行号。`live` 反映准备投递时能否为该回复分配有效的任务名。匹配不完整时省略该项，后续重试不能替代首次回复。

用 once-014326 与 receiver-020341 回放，前者在第 77584 行得到失效名称，后者在第 75749 行得到有效名称。两轮应用的首条直接审计消息分别到第 78171 和 76342 行才出现。后者的 dmd 也成功打开两份 CoreData 模型并向 Setup 发回消息。仍需单独核对场景就绪、启动覆盖层移除和实际显示。

在 application-010446 冷启动中，Setup 的 PID 38、40 均完成了上述登记。RunningBoard 在首条来自应用的审计消息到达前查询任务名失败，随即要求移除作业。PID 40 还在加载 Wi-Fi 页的表格单元时退出。准备新测试根时，核对 `WiFiKitUI.framework` 下的 `WFAdditionalSetupTableViewCell.nib` 和 `WFBuddyNetworkListCell.nib`。该轮记录了两次 F9 短按及两次侧边键队列读完，第一次之后面板熄屏。窗口正常关闭，尚未核实再次点亮、主屏和应用切换。

在 foreground-013145 冷启动中，Setup 首次打开了 `WFAdditionalSetupTableViewCell.nib`，随后反复查找 `com.apple.dmd`。SpringBoard 同时查询 `com.apple.sleepd.sleepserver`。两项服务对应原版 `/usr/libexec/dmd` 与 `SleepDaemon.framework/sleepd`。补充资源后使用全新数据卷，分别核对报告中的 `services["com.apple.dmd"]`、`services["com.apple.sleepd"]`、来回消息和实际窗口。首次运行保持禁网，不写入注册或激活状态。仅凭缺失服务的重试次数无法确定界面等待的原因。

在 once-014326 中，sleepd 已同 SpringBoard 双向通信，dmd 在 CoreData 打开模型时收到空 URL 并退出。固件工具不递归提取目录，需分别提取 `DeviceManagement.framework` 及其 `DMDEffectivePolicies.momd` 和 `DMDConfigurationDatabaseModel.momd`。检查每个目录的 `VersionInfo.plist` 及其指定的原版模型文件。只创建同名目录无法让 CoreData 加载数据模型。

在 backboardd 日志中，`panel-method=5` 对应 SwapEnd。检查同次交换的令牌、图层掩码、表面及尺寸。初次熄屏前可能提交清空图层的请求，其表面和尺寸均为零。即使此时交换和等待成功，也不应计入首帧。只有带实际内容的 `system-scanout` 才会发布到桌面窗口或进入截帧检查。

在 24C69 上，`iNT/tools/firmware/phase5a.paths` 是已有系统根及 `uikit.paths`、`home.paths` 以外的补充清单，含设备服务、SpringBoard 资源、原版 Spotlight 和“设置”。`-paths` 只提取目录顶层普通文件，此清单没有覆盖整套固件。可用 `$files = Get-Content iNT/tools/firmware/phase5a.paths` 及 `./build/iuwp-firmware.exe -paths -out build/ios-5a-extra $ipsw @files` 提取到新的临时目录，再按相对路径补充同一版本的只读测试根。另从同版 OS Cryptex 补充 `pkd` 依赖的 `PlugInKitDaemon` 二进制：`./build/iuwp-firmware.exe -device d27ap -volume 'Cryptex1,SystemOS' -paths -out build/ios-5a-extra/System/Cryptexes/OS $ipsw System/Library/PrivateFrameworks/PlugInKitDaemon.framework`。若 backboardd 在查询 `com.apple.wirelessperception.session` 后等待，检查 user/501 域的 wirelessperceptiond 是否真正启动并返回消息。加入该可执行文件后需使用新的诊断目录，避免沿用缺失任务清单。

`--prepare-log-dirs` 在新卷创建 `db/diagnostics`、`db/uuidtext`、`log/com.apple.xpc.launchd` 和 `logs`。`--prepare-user-dirs` 创建 `root/Library/Preferences`、`mobile/Library/MobileContainerManager`、`mobile/Library/Caches`、`boot`、`keybags`、`run` 和 `tmp`。iDroid 新卷自动执行这两项，完整服务卷按参数选择。由 launchd 自行创建 utmpx。容器管理服务有时早于 SpringBoard 启动，需有缓存父目录才能创建自己的子目录。由客体生成容器、应用索引和测试会话。虚拟数据卷使用宿主文件系统，没有 iOS 硬件加密。只用于隔离的测试数据。报告记录目录和私有桥摘要。原始日志、数据卷和固件留在本机。

排查 LaunchServices 时先核对 `ContainerManagerCommon.framework/User.plist` 及同目录引用的配置。24C69 上缺少配置会使容器服务返回错误 149，lsd 随后因取不到用户容器而中止。若容器服务进入 ICU 后在 libc++abi 的 LDRAA 指令中断，请重新运行构建脚本并执行 `tests/cache.py Cache.test_auth_page`，确认使用了配套的 Unicorn 和客体探针。

`phase5a.json` 另输出三项只读聚合验收诊断，均沿用严格的 PID、审计版本、UID/GID 及平台签名关联，不替代人工或独立画面验收，也不放宽 `firstFrame`、`homeScreen`、`interaction`、`phase5A` 既有门禁：

- `firstBootReadiness`：列出 13 项首次启动关键服务（含 `SpringBoard`、`backboardd`、`runningboardd`、`lsd`、`containermanagerd`、`usermanagerd`、`keybagd`、`applekeystored`、`configd`、`distnoted`、`profiled`、`budd`）的核验状态、AppleKeyStore 缺失/查找记录、`keybagd` 直接初始化退出码、`lsd` 缓存索引应用，以及基于真实资源与场景事件的界面状态分类（`no-frame`、`welcome-coversheet`、`passcode-gate`、`setup-onboarding`、`app-active-or-home`、`unknown`）。其下的 `setupLifecycle` 分别核对 Setup 的冷启动预热（`warmupReady`）、欢迎层下后台化（`backgroundedUnderLock`、`detached9d0b`、`suspendRequested`/`suspendSucceeded`）、上滑后重返前台（`postSwipeReactivated`，要求无密码页资源加载且具备上滑后的直接 IPC、QuartzCore 同步/提交与新送显）以及 RunningBoard 看门狗 `0x8badf00d` 终止（`watchdogDetected`）。
- `settingsRoundTrip`：独立追踪“设置”（`com.apple.Preferences`）的往返阶段——前置条件（`lsdIndexed`、`iconStateLocated`，同时识别 `NSIRD_SpringBoard_*` 临时目录原子保存）、启动及首帧 QuartzCore 同步与送显（`launched`、`firstFrameSynced`）、上滑返回主屏与后台化证据（`returnedToHome`），以及再次激活（`reactivated`），并严格区分同 PID/版本恢复的 `warm` 与重新 `posix_spawn` 的 `cold-relaunch`；任一阶段缺失、顺序颠倒、看门狗 `0x8badf00d` 或进程崩溃均判定未通过。
- `exitClassification`：优先解析宿主在 `--trace` 下输出的结构化 `boot-shutdown reason=... exit=...` 记录，兼容旧日志的 `runtimeExitCode`/`timedOut`/`runtimeDiagnostic`，明确区分正常退出（`window-close`、`guest-exit`、`clean-exit`）与 125 各类原因（`budget-timeout`、`instruction-budget`、`no-frame`、`guest-abort`、`critical-child`、`runtime-error-125`、`collector-timeout`）。

### Phase 5A 低频启动诊断

使用同一份 x64 宿主，在原有 phase5a.py 采集参数后增加 `--boot-metrics`。默认仍采集完整 `--trace`。低频模式仅在宿主环境启用 `IUWP_BOOT_METRICS=1` 和 `IUWP_PROFILE_TRANSLATION=1`，清除额外的逐 PC 和路由采样开关。不会向客体注入这些变量。每次使用独立的新证据目录和新数据卷。

运行 `python iNT/tests/boot_timing.py <证据目录>` 可读取 launchdFirstTick、workerMilestones、workerLoads、cpuSamples 和 launchServices。以 launchdFirstTick 为参考，将客体 tick 差乘时钟除数再除以 24000000 得到宿主秒数。每个映像的首次时钟只说明执行已到达该采样点。创建返回与子进程可以交错，挂起时间也可能计入。低频诊断每个 lsd 映像最多记录 2048 条不同清单路径。只有首次成功打开计入额度，旧日志仍按首次时间去重。触顶标记 manifestLimitReached，分配失败时仅停止采样并标记 manifestAllocationFailed。extensionTicks 同时接受 ExtensionKit 下的直接扩展和 24C69 使用的 ExtensionKit/Extensions 目录中的直接扩展，不统计包内嵌套插件。不要把缺样计作零，或将清单访问计作索引发布。

在 workerMilestones 的每条 spawns 记录里，stages 以宿主壁钟微秒列出成功创建的各阶段。按顺序为路径解析和打开、映像读取及策略检查、身份和 IPC 等启动数据准备、标准流复制及独立日志创建、继承属性及命令行配置、CreateProcessW、绑定及发布。挂起启动不含后续恢复等待。各段含调度等待，不能当成 CPU 用时。旧记录没有 stages，残缺的分段行不参与统计。

可单独使用 `--boot-cpu-headroom` 试验普通服务模拟线程的处理器分配。默认关闭。当前只在无已有亲和性限制的 8 逻辑处理器 x64 宿主上，对扩展 D27AP 启动中 launchd 的普通直属服务模拟线程使用逻辑处理器 1–7。保留 Windows、IPC、代理、前台应用和已验证的建库服务使用全部处理器的能力。经路径、签名和凭据核验的 MobileGestaltHelper 和 usermanagerd 在此模式下按建库服务调度。离开映像时恢复原线程掩码，不改变进程优先级类。报告中的 bootCpuHeadroomRequested 和 bootIpcReserveRequested 只表示请求开关，完整追踪的 boot-cpu-headroom applied=1 才表示该线程实际启用。使用相同构建、新卷和相同采集模式复测，分别比较服务就绪、进程总数及实际界面响应。

此模式省略逐调用身份和输入证据，phase5a.json 的 evidenceMode 为 metrics。boot_acceptance.py 不接受它作为图形或整机验收。正式测量请移除该选项，以新卷复测。

### Phase 5A first IPC connection and RPC timing

Build the host and `iuwp_phase3.dll` together. Verified launchd sessions with more than 64 process slots request up to eight ready IPC server threads by default. PID 1 creates and replenishes them in the background. Each thread serves a single private pipe after bootstrap authorization. An empty reserve falls back to ordinary thread creation. Set the host variable `IUWP_BOOT_IPC_RESERVE` to `0` or `1` for paired runs on separate fresh volumes. Guest environment overrides do not affect this option. Older bridges use the previous explicit opt-in behavior.

For detailed tracing, set `IUWP_BOOT_ROUTE_ID=40000000` and `IUWP_BOOT_ROUTE_FILE` to a new absolute `boot-routes.log` in the evidence directory. Use trace mode and run `python -B iNT/tests/boot_ipc_waits.py <evidence-directory>`. For each peer pair, `rpcPeers[].slowest` identifies the longest complete request by serial. The host monotonic timestamps separate request queue time (including service startup), time between request dequeue and reply enqueue (including nested work), and reply queue time. These intervals exclude caller-side processing. A reply grant alone cannot establish that a guest thread was blocked. Older or incomplete traces retain their delivery status without inferred durations.

## Reuse x64 code during a system session

Set the host environment variable `IUWP_BOOT_NATIVE_BODIES=1` before starting System Mode to let the launchd translator publish short native integer sequences to its direct system workers. This is opt-in. Stop the session to discard the anonymous section. No persisted history is required. With tracing or boot metrics, engines report `native-bodies published=... reused=...` on destruction. Counts include retranslations and exclude processes forcibly terminated by Windows.

Only the producer can write the section. Workers map it read-only and never execute it in place. Each worker fetches and decodes its own A64 words, checks the PC, CPU flags, length and direct branch eligibility, then copies a matching straight-line x64 body into its own translation cache. The local backend regenerates the poll, constant pool, guest PC update, jumps and exit addresses. Unsupported instructions, instrumented blocks and mismatches use ordinary translation. This path currently covers a subset of integer operations ending in B or BL. It does not share mutable links or reduce the size of each worker's code reservation.

For a System Mode comparison on x64, keep `IUWP_BOOT_NATIVE_BODIES=1` in both runs. Leave `IUWP_BOOT_NATIVE_PRODUCERS` unset for launchd alone. Set it to `1` on the host to reserve two additional anonymous sections of 16,384 slots each (11.875 MiB total extra mapping capacity). Each section has one writer. The verified launchd host gives the first to an eligible signed direct service and the second to a verified xpcproxy host. This reserves a producer for service replacement after the early boot utilities. Recheck the service role and signing flags on image replacement, closing writer authority before leaving the permitted role. No producer can write another producer's section. A failed or exited producer leaves its completed slots available and its section is never reassigned.

Each section starts with a 64 KiB tag directory. A writer publishes a nonzero tag after completing the slot. A reader skips ineligible blocks before probing the directory. Matching tags still require full key and instruction checks. Use the same host build throughout a session because the anonymous layout changed.

Workers check launchd first. They only probe peer sections on a miss and skip their own section. The `native-producers slot=... hits0=... hits1=...` report identifies a reader (0), early writer (1) or proxy writer (2). The two hit counts are subsets of `reused`, respectively from the early and proxy sections. Engine reports can repeat for the same worker after exec. Compare counts and CPU time at equivalent boot milestones. A higher hit total alone does not establish lower startup cost. The comparison includes the two additional mappings.

The x64 `tests/unicorn_native.c` fixture runs a parent, two one-section writers and a reader. It checks Windows mapping rights and different instructions at identical guest PCs across all three sections, including mismatch, hook, branch, budget, register and execute-revocation checks. Protected pages check access boundaries. Matching tags with different instructions and lengths exercise collision handling. See the [optional unit probe](jit-2/directory.md) for cold and warm measurements.

Run `./build.ps1 -Test` from iNT to exercise both process roles, code changes, hooks, budget exits, execute permission revocation and region recycling. Measure complete sessions separately before drawing conclusions about boot latency.

## Optional dyld precompilation on Windows x64

The translated iOS host can learn block entry points from an actual launch. Use an existing, private host directory outside all guest mounts. Set just one of the two directory variables in a fresh PowerShell session. Both unset is the normal launch mode. Setting both disables the feature.

From `iNT`, after building the host and the `dispatch` guest, replace `$system` with a prepared iOS root and run the same executable twice.

```powershell
$history = (New-Item -ItemType Directory -Path "build/dyld-$([guid]::NewGuid())").FullName
try {
    $env:IUWP_DYLD_RECORD = $history
    ./build/iuwp.exe --sysroot $system --network off ./build/dispatch
    $env:IUWP_DYLD_RECORD = $null
    $env:IUWP_DYLD_PREWARM = $history
    ./build/iuwp.exe --sysroot $system --network off ./build/dispatch
} finally {
    $env:IUWP_DYLD_RECORD = $null
    $env:IUWP_DYLD_PREWARM = $null
}
```

The same variables apply to normal System Mode host launches and their translated workers. The launchd policy adapter may install hooks after loading, so the host skips images with a service policy. Recording samples the first 256 budget polls, retaining up to 128 distinct offsets into the read-only executable dyld segment. Each file contains offsets, an executable UUID, the segment digest and a checksum. A later recording replaces that executable's history. Missing, malformed and stale histories leave translation to demand.

Replay uses the current process's configured engine while the host sets up services and system information. It cancels outstanding work before the first commpage mapping. A pending read or the current block can still delay the join. The diagnostic `prepared` counts completed requests. It can be zero and does not measure hits, time saved or full boot performance.

Run `python -B tests/dyld_startup.py $system` for the firmware-backed regression. Add `--system-binary "$system/usr/libexec/xpcproxy"` to check a standalone, instruction-limited firmware launch. Use `--require-prewarm` when measuring whether any request completed in the available window.
