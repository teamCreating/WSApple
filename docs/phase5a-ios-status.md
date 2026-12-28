# Phase 5A · iOS 系统引导与交互现状

2026-12-28（UTC+08:00）｜源码核对至 `00d1273`｜Windows x64 · iOS 27.3 · D27AP 24C69 · RTX 3050 Laptop GPU

**部分通过，尚未完成[阶段验收](phases.md)。** 原版 launchd、SpringBoard 和 backboardd 已运行。预置主屏下曾触控打开“设置”，精简冷启动也有符合时限的 GPU 画面。保留固件作业策略、使用全新数据卷时，SpringBoard 仍在等待应用索引映射。第 104–106 轮均未启动设置向导（Setup），没有系统画面，无法在这条路径上验证主屏交互。

## 已验证到哪一步

| 场景与本地证据（`build/` 下） | 已验证 | 仍缺什么 |
| --- | --- | --- |
| 预置主屏、CPU 合成，`phase5a-home6-12-20261226-1103`、`phase5a-home9-12-20261226-1243` | home6 触控图标后启动 Preferences，截图可见“设置”界面。home9 再次记录主屏和“设置” | 两轮均未核实设置首帧同步、返回主屏和再次激活 |
| 预置主屏、GPU 合成，`phase5a-gpu-current-u` | 主屏截图与 DirectComposition 提交匹配，窗口上传 0 字节 | 图标仍有占位内容，未在本轮验证触控往返 |
| 精简冷启动，`phase5a-battery-06`，标签 `baseline/24c69-powerd-battery` | powerd 和 batteryintelligenced 映像通过核验。D3D12 零上传上屏 **164.281 秒**，正常关窗。画面可见状态栏、信息按钮及手势条 | 禁用了 691 个缺少程序的作业。只验证到欢迎层，未确认进入主屏 |
| 扩展冷启动，`phase5a-all-104` 至 `106` | 每轮均核验 13 项首次启动关键服务映像，AppleKeyStore 查询成功，选中 RTX 3050 | 未观察到索引映射回复、Setup 启动或系统上屏。服务 API 就绪度和主屏交互待验证 |

前三项均为 64 个进程槽位，停用缺失作业。预置主屏两项使用时钟除数 12 并跳过首次设置。精简与扩展冷启动均使用除数 4、离线、BGRA8、`390x844@3`，不预置主屏。历史截图与操作记录见 [walkthrough](../walkthrough.md) 中的 home6、home9、gpu-current-u 和 battery-06。各轮分别判定，不能拼成一次完整启动。

## 最近三轮扩展冷启动

每轮使用全新数据卷、192 个进程槽位，保留固件作业策略，执行预算 240 秒。[图形回归](../iNT/tests/boot_regression.py)要求从窗口启动到同一帧的 RTX 3050 零上传上屏 **小于 180 秒**。还需核对截图内容、指定服务和退出结果。GPU 探测成功只说明选到了设备。

| 轮次 | 已核验映像 / 跟踪标签 | 额外指定映像 | 第 180 秒已扫描应用 | 扫到第 76 个应用 | 退出分类 |
| --- | ---: | ---: | ---: | ---: | --- |
| 104 | 191 / 724 | 4 / 4 | 40 | 205.32 秒 | `budget-timeout`，宿主退出 125 |
| 105 | 186 / 724 | 3 / 4 | 20 | 232.94 秒 | `collector-timeout`，无宿主退出码 |
| 106 | 186 / 724 | 3 / 4 | 57 | 196.99 秒 | `collector-timeout`，无宿主退出码 |

- **映像核验**按服务标签计数，包含按需作业。第 106 轮还有 531 项未见启动尝试，7 项尝试后未核验目标映像。四项指定服务为 powerd、batteryintelligenced、powerexperienced 和 audiomxd。后两轮仅 batteryintelligenced 停在 xpcproxy，未见目标映像崩溃。与此同时，symptomsd 从第 104 轮的代理阶段推进到以 UID/GID 24/24 执行目标映像。
- **扫描计时**以 launchd 首个 `trap[-3]` 为起点，按 [boot_timing.py](../iNT/tests/boot_timing.py) 的 24 MHz 时钟和除数折算。取 lsd 首次成功打开各应用 `Info.plist` 前最近的时钟记录，按应用去重。第 76 项是本轮扫描计数，不能据此判定索引已发布。此计时与窗口上屏计时起点不同。
- **对照限制**三轮固件根哈希相同（`f52145c276b1…`）。第 105、106 轮宿主和桥均相同（`832a81f7ac13…`、`e962df950244…`），第 106 轮将固件根和运行目录从 D 盘移至 C 盘。两次扫描耗时差异不足以确定原因。第 105 轮 SpringBoard 第 41 个事件是 `commcenter.xpc`，另两轮是 `dmd.policy`，跨轮应按请求名称与回复权匹配。

## 下一步先查什么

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
