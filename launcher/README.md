# Windows 上的 WSUAP 启动器

点击启动器左上角的 Logo，可预览并切换笑脸窗口（默认）、复古电脑、活力手机和蓝绿立方。选择保存在当前用户配置的 `Launcher/logo.txt` 中，重启后仍生效。窗口图标跟随选择，资源管理器中的程序图标固定使用笑脸窗口。构建脚本会从项目原图生成 16 至 256 像素的多尺寸 ICO。

在 Windows 10 22H2 x64 上使用 WinUI 3。构建需要 PowerShell 7.3+、.NET 10 SDK、Visual Studio 2026 Build Tools（含 Windows SDK 和 C++ 工具）、Git、uv，以及[系统模式的本机工具链](../docs/ios-system-mode.md#1-构建图形宿主)。在项目根目录运行以下命令。

```powershell
# 首次准备系统图形后端。已有 wsm_reims.dll 或外部 WSM_REIMS_DLL 时可跳过。
./wsm/scripts/build-vgpu.ps1
./build.ps1 -Launcher
./build/Launcher/WSUAP.Launcher.exe
```

已有 x64 宿主、UIKit、会话桥、系统图形组件、Python 环境和固件工具时，可用 `./launcher/build.ps1` 单独重建界面。构建输出包含 Windows App SDK 运行时。保留项目目录结构，启动器使用仓库里的 iNT 和 PowerShell 脚本。

界面参照 Microsoft 的[响应式布局断点](https://learn.microsoft.com/zh-cn/windows/apps/design/layout/screen-sizes-and-breakpoints-for-responsive-design)。窗口宽度达到 1008 有效像素时，安装步骤和启动模式并排显示。640 有效像素及以下时缩小页边距，应用库操作移到搜索框下方。

## macOS 与 WSM

首屏可直接切换到 **macOS**，无需先配置 iOS。点击“选择启动器…”并确认可信的完整 [WSM 启动器](https://github.com/teamCreating/wsm/tree/b054a4d59f398e1c2b21d7d4a3ecb19167c84c9d/launcher) 目录中的 `Wsm.Launcher.exe`。WSM 面向 Windows 11 x64，客户机需要 Vulkan 和 D3D12。选择会保存在当前用户的 `Launcher/wsm-launcher.txt`。忘记路径会恢复自动查找，依次检查 `build/WSM` 和 `wsm/target/launcher`，不会删除实例。

WSUAP 通过 WSM 自带的实例库工具读取列表、使用已就绪的固件创建实例或导入原实例目录。点击“打开 WSM”管理固件，点击“在 WSM 中查看”后可在原生窗口启动或返回客户机。编辑也由 WSM 负责。返回 WSUAP 时列表自动刷新，也可手动刷新。两边使用同一份 WSM 数据，iOS 空间清理不管理这些数据。

开发时可选择将完整输出复制到本项目的 `build/WSM`。请使用独立的上游仓库，避免混用本项目中的旧版命令行组件。源码构建还需要上游要求的 Rust、C++、WinUI 工具和 NuGet CLI。

```powershell
# 已有上游构建产物时
./launcher/build-wsm.ps1 -LauncherDirectory C:/src/wsm/target/launcher

# 或从已验证的上游版本构建
git clone https://github.com/teamCreating/wsm.git C:/src/wsm
git -C C:/src/wsm checkout --detach b054a4d59f398e1c2b21d7d4a3ecb19167c84c9d
git -C C:/src/wsm submodule update --init --recursive
./launcher/build-wsm.ps1 -SourceDirectory C:/src/wsm

# 先关闭 WSM，再使用隔离配置验证原生窗口和实例选择
./launcher/test.ps1 -WsmDirectory ./build/WSM
```

## 空间管理

在「系统设置」的下载位置旁或右上角「更新与支持」菜单中选择「空间管理」。可以查看各位置的磁盘可用空间，展开系统、系统数据、应用和卸载归档，按大小查看详细目录。点击路径可在文件资源管理器中打开。更改位置只影响之后的固件下载和安装，原有文件不会迁移。

扫描范围包括当前系统、当前下载位置下的同版本安装、启动器系统数据和当前应用库。文件大小按逻辑长度统计，共享文件可能重复计入，链接和无法访问的项目会跳过。清理后以重新读取的磁盘可用空间为准。

清理前先关闭通过启动器运行的应用和系统。可分别勾选下载位置中的指定 IPSW、对应的未完成下载和启动器生成的应用与系统日志。确认列表中的文件将永久删除。删除未完成下载会失去续传进度。已安装的系统、应用数据和卸载归档不会被清理。

## 本机能力

启动时会在后台检测设备。展开标题下方的「本机能力」查看 CPU、已配置的启动模式、GPU 和 NPU。更换驱动或添加组件后可点击「重新检测」。检测在本机完成，无需先下载 IPSW，也不会阻止使用启动器。

- **GPU (Vulkan)** 检查系统模式的 Metal 组件和内置图形桥，读取默认适配器名称并执行一次 1×1 像素清屏和读回。测试通过仅表示基础图形路径可用。指定了 `WSM_REIMS_DLL` 时，启动器不会在检测中加载自定义库。
- **NPU (Core ML)** 检查 Windows x64、应用模式的 Core ML 桥、OpenVINO 插件及其实际枚举到的 NPU。Windows 能看到计算加速设备时仍可能缺少运行组件。源码构建可运行 `./build.ps1 -Npu`，详见 [NPU 支持范围和测试](../iNT/docs/NPU.md)。`IUWP_COREML_NPU=0` 会禁用自动加速。
- 两个检测进程相互独立，各自限时 12 秒。设备可用不代表每个 IPA 都会调用该设备。检测不会加载应用或编译模型。

## 首次使用

1. 选择下载和安装位置。默认目录是 `%LOCALAPPDATA%\iUWP\Launcher`，更改后在所选目录下使用 `WSUAP` 子目录。建议预留 25 GiB。下载前检查空间，原始镜像约 10.84 GiB，安装后仍保留。
2. 点击「下载 IPSW」直接从 Apple CDN 获取 iPhone14,7（D27AP）的 iOS 27.3（24C69）。暂停后再次点击下载可续传。SHA-256 通过后才会将临时文件改名为 IPSW。也可手动选择同版可信 IPSW，本地文件检查 BuildManifest 中的设备和构建号，来源由用户确认。
3. 点击「开始安装」。提取器可能联网获取 Apple 恢复元数据。安装会提取 UIKit、主屏幕、信任缓存、共享缓存和服务资源。仅在完整安装 24C69/D27AP 时允许[已知缺失的 8 个服务程序](../iNT/tools/firmware/phase5a_services.py)，其余程序缺失仍会报错。宿主验证通过后再发布目录。重复安装使用新目录。
4. 已有系统时，点击「使用已有系统目录」选择含 `usr/lib/dyld` 的根目录。下次启动自动复用。只有应用模式资源的目录仍可打开应用库。

## 启动与管理

- **系统模式** 通过 `wsapple.ps1 ios --boot` 打开 iNT 窗口。使用默认 iDroid 策略、独立数据卷、390×844@3、192 进程上限并关闭网络。关闭 iNT 系统窗口即可结束会话。
- **使用兼容时钟** 默认不勾选。系统时钟默认以宿主速度的 1/3 运行，让动画和手势更快更新。若系统或应用启动超时，可在启动前勾选此项，恢复原来的 1/6 速度。该设置同时影响系统内的计时器和应用超时，实际帧率还取决于 CPU 与图形负载。重新打开启动器后恢复默认值。
- **应用模式** 使用 `ipa.py` 的安装目录和版本检查。可以安装、按名称或标识符搜索、更新、启动及卸载 IPA。运行中再次启动会尝试唤回窗口。卸载保留应用与数据的归档，路径会显示在窗口下方。只安装可信应用。
- 启动器用当前安装版本的声明选择应用组。仅有一个有效应用组时使用应用私有目录，多个组时保留手动选择，不自动共享其他应用的数据。
- 窗口按 iPhone 的支持方向和首选方向打开，并随连续提交的画面转向。命令行使用 `ipa.py run --window --auto-uikit --auto-group --display auto --sysroot <目录> -- <标识符>` 可复用此行为。显式指定分辨率时保持固定窗口方向。
- 默认复用 iNT Manager 的 `library.json` 中的应用库，未配置时使用 `%LOCALAPPDATA%\iUWP\Apps`。系统选择保存在 `Launcher\system.txt`，下载位置在 `Launcher\storage.txt`，每个系统路径对应单独的 `Launcher\SystemData` 子目录。可用绝对路径环境变量 `INT_MANAGER_PROFILE` 隔离上述配置与应用库。

## 验证

在交互式桌面运行 PowerShell 7.4+。测试在 `build` 下创建独立配置，不改动日常应用库。省略参数只检查首次引导。完整测试需要预先准备 TapLamp 样例和可用系统目录。

```powershell
./launcher/test.ps1
./launcher/test.ps1 -Sysroot D:/ios/firmware -Ipa ./iNT/build/TapLamp.ipa -Identifier org.ioswine.fixture.taplamp
./iNT/.venv/Scripts/python.exe -B ./iNT/tools/firmware/test_phase5a_services.py
```

调试系统模式时，可在启动器进程启动前设置环境变量 `INT_LAUNCHER_SESSION_LOG=1`。启动器将每次系统会话的标准错误写入当前配置的 `Launcher/system-<UTC时间>.log`，每份最多 256 MiB。日志可能包含本机路径和应用数据，默认关闭。

## 开发者模式

从右上角「…」打开「开发者模式」，开启自定义启动设置，调整后点击「保存」。主窗口会显示两个模式的联网权限，点击该区域可再次编辑。设置按当前用户配置保存在 `Launcher/developer.json`，只对新进程生效。复用已有窗口时请先退出原应用。关闭开发者模式会保留配置并恢复普通启动行为。「恢复默认」后再保存才会清除自定义值。

- **系统服务** 普通模式固定使用 Lite（iDroid）。开启开发者模式后可在「系统」中选择 Lite、实验性 Full 或可信的自定义 TSV 策略。Lite 自动启用空闲退出，其他配置可单独选择。Full 沿用独立的 `-full` 数据卷，自定义策略按文件路径分卷。关闭开发者模式立即恢复 Lite，保留上次选择。
- **显示与运行限额** 支持窗口、窗口并截图、仅截图、离线触控诊断、无窗口显示及无显示设备。尺寸可输入 `宽x高@倍率`。无窗口运行需设置超时毫秒数或指令上限，并自动记录日志。启动时为每次采集在 `Launcher/SystemData` 下生成新路径。
- **性能与网络** GPU 策略独立于服务配置。可设置 NPU、CPU 合成、CPU 预留、IPC 预留线程、x64 翻译代码共享和工作进程发布。三态开关的横线表示继承宿主设置。进程上限为 2–224，离线时钟除数为 1–64，联网时使用原速。系统 IPC 跟踪通过 `--trace-boot-ipc` 显式启用，同时开启详细跟踪。
- **客体环境** 按行输入 `NAME=VALUE`，分别传给 `--system-env` 和 `--guest-env`。环境值只保存在当前启动器进程中，会出现在命令行参数中，请勿放入凭据。
- **应用** 可以设置固定尺寸或自动方向、网络、NPU、Metal、强制 UIKit、窗口复用、私有应用组自动选择、剪贴板（自动、进程内私有、独立进程私有、关闭）和 notifyd（自动、强制原版、关闭）。私有剪贴板会启用 UIKit。允许加速仍需驱动、桥接组件和兼容模型。现有环境变量限制继续生效，允许剪贴板只使用应用已有的授权规则。
- **网络** 两种模式默认关闭。回环可访问本机服务，客户端模式还允许对外 TCP 连接和 DNS。应用设置适用于所有从该启动器新开的 IPA。
- **诊断** 可以记录会话标准错误、系统启动指标、应用服务调用或完整执行跟踪。开启指标或跟踪会自动保存对应日志，每份最多 256 MiB。跟踪会影响性能，记录可能包含本机路径及应用数据。请按需启用并定期清理。
- 运行 `./launcher/test-developer.ps1` 可离线验证设置存取、默认参数、独立数据卷、时钟约束和配置校验。

## 任务进度

窗口底部显示当前步骤和已用时间。IPSW 下载、SHA-256 校验和 IPA 哈希按实际字节数显示进度。固件安装按提取批次或缓存任务计数，IPA 安装和更新按解压文件计数。百分比只表示当前步骤的完成比例。系统服务提取期间显示累计提取文件数，无法预知总量时使用活动条。应用库刷新、卸载归档和日志压缩也会显示当前操作。

## 更新与反馈

点击窗口右上角的「…」打开菜单。新菜单支持英文和简体中文。

- 每次启动都在后台检查 [GitHub 最新版本](https://github.com/teamCreating/WSUAP/releases/latest)，发现新版时自动弹窗。若正在操作，完成后再弹窗。选择「稍后提醒」可保留页内更新入口，下次启动仍会检查。也可手动检查或打开发布页。有兼容的更新包时，点击「更新并重启」并确认，即可在应用内下载、校验和安装。下载期间可以取消。构建时默认读取最近的可达版本标签（如 `v0.1.0` 或 `0.1.1`），也可用 `./launcher/build.ps1 -Version 0.1.1` 显式指定。没有版本信息时仅在手动检查时显示线上版本。
- 「导出日志」保存 ZIP，包含本次启动器最近 1000 条记录，以及当前配置下最近的系统日志和应用日志各一份（如有，可能来自之前的会话）。分享前请检查本机路径和应用数据。
- 「新建 GitHub Issue」打开浏览器，预填复现步骤模板、启动器版本、Windows 和 .NET 版本。日志不会自动上传。请补充问题描述并确认提交。

### 应用内更新

更新前请关闭其他启动器实例、应用和系统会话。安装目录需要可写，更新时需保留足够空间存放 ZIP 和解压内容。启动器检查 GitHub 资产的大小、SHA-256、目录结构和程序集版本。安装助手等待启动器退出，再替换文件并重新启动。替换失败或新版在 5 秒内异常退出时尝试恢复旧文件。断电或强制终止安装助手时无法保证自动恢复。

- 发布版优先使用 `WSUAP-<标签>-windows-x64.zip` 完整包，包内以 `WSUAP/` 为根目录。安装时覆盖同名程序文件，保留包外文件。请将自定义数据保存在程序文件之外。
- MSIX 安装版通过发布页下载新版安装包。源码目录即使使用完整包也只更新启动器。缺少兼容包或 GitHub SHA-256 摘要时，保留发布页链接。
- 构建后使用 PowerShell 7.6+ 运行 `pwsh -NoProfile -File ./launcher/test-update.ps1`，在临时目录验证校验失败、更新、重启和回滚。

使用低于 GitHub 当前发布版的测试构建时，运行 `./launcher/test.ps1 -ExpectUpdate` 可验证连续启动时的弹窗及暂缓更新操作。此测试需要网络连接和可用的更新包。

运行 `./launcher/test-support.ps1` 可离线检查版本解析、ZIP 内容和 Issue 草稿。
