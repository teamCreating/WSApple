# WSApple 架构总览与开发路线

[WSApple](https://github.com/teamCreating/WSApple) 的两个目标是在 Windows 上运行完整的 macOS、iOS 用户态环境，以及从 Windows 直接打开单个应用。两种入口共用 Darwin 兼容核心。将正在运行的实例移到另一端继续操作属于 Phase 6 的验收目标。当前实现见[模块边界](../ARCHITECTURE.md)，各阶段的复测入口见[实施与验收手册](phases.md)。

## 总览

**一套核心，两个平台，四项验收。** WSApple 融合 iNT 的应用与窗口能力、WSM 的多进程与系统服务能力。融合后独立开发，Rust 与 C++ 按模块分工，每项公共规则只维护一份。

| 平台与体验 | 原项目可追溯的起点 | WSApple 的目标验收 |
| --- | --- | --- |
| macOS 完整用户态 | WindowServer 已显示登录画面 | 键鼠登录，操作 Dock、Finder、Terminal，注销并重启验证文件 |
| iOS 完整用户态 | 早期系统引导已有检查点，主屏未就绪 | SpringBoard 主屏打开应用、返回、重启恢复 |
| macOS 应用集成 | 已在无桌面环境查询应用注册信息 | 从 Windows 直接打开文本编辑器，输入、保存并唤回 |
| iOS 应用集成 | Calculator 已能在 Windows 打开并唤回 | 在主屏和 Windows 间移交同一实例，保留计算状态 |

**主线进度**　[Phase 0](phase0/README.md) 保留 `7b3585b` 的执行基线与原始 `XPACI` 失败。[Phase 1](phase1.md) 记录在 Windows 11 x64 上验证的 iOS 27.3 和 macOS 27.3 固件、数据隔离与写保护。[Phase 2](phase2.md) 统一了装载与 ABI，并加入 arm64e 取指适配。[Phase 3](phase3.md) 统一两端的 Mach IPC。最近一次整合检查见[开发记录](../walkthrough.md)。

[Phase 4 系统会话](phase4.md)在 Windows 11 x64 上复测了两端的引导和按需服务。macOS 在核心作业启动后按需加载偏好设置服务，iOS 的 SpringBoard 经 launchd 查询 notifyd 并完成跨进程请求与应答。新增依赖超时或崩溃后，两端的 ARM64 测试编辑器都能沿用原连接继续编辑和撤销。

[Phase 5A 的 iOS 引导](../iNT/docs/TESTING.md#ios-5a-进程证据)已记录 SpringBoard 与 backboardd 之间的事件队列和远程渲染上下文。[macOS 图形登录](../wsm/README.md#phase-5-系统服务与图形登录开发中)仍需验证可交互的桌面与注销。[Phase 5B iOS 独立窗口](phase5b-ios.md)另用 iNT 应用模式验证快捷方式唤回、环境隔离、中文输入及保存和取消。SpringBoard 与独立窗口间的同实例交接留待 Phase 6 验证。

## Phase 0–6 开发路线图

沿用 [WSM 的阶段顺序](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/07-roadmap.md#L25-L35)。每个阶段先获得能运行的结果，再用可重复的测试判定是否通过。图中箭头表示验收依赖，工作可以提前并行。

```mermaid
flowchart TD
    P0["Phase 0 · 执行基线"] --> P1["Phase 1 · 固件与数据"]
    P0 --> P2["Phase 2 · 装载与虚拟内存"]
    P1 -->|真实固件验收| P2
    P0 -.->|可提前开发| P3["Phase 3 · 多进程与 Mach IPC"]
    P2 -->|共享映射联调| P3
    P3 --> P4["Phase 4 · launchd 与按需服务"]
    P3 -.-> G["窗口归属与提取预研"]
    P4 --> A["Phase 5A · 完整用户态"]
    P4 --> B["Phase 5B · Windows 独立应用"]
    G -.-> B
    A --> C["Phase 6 · 同实例双向切换、持久性与性能"]
    B --> C
    classDef full fill:#d1fae5,stroke:#059669,color:#122638
    classDef app fill:#ede9fe,stroke:#7c3aed,color:#122638
    class A full
    class B app
```

**两条产品线并行。** Phase 5A 验证完整用户态，5B 验证 Windows 独立窗口。每个平台分别通过 5A 和 5B 后即可进入 Phase 6。最终要同时验证两个平台的四项使用场景。

**高风险能力提前试验。** 从 Phase 3 开始验证能否单独识别应用窗口、对话框和输入焦点。若发现跨进程通信问题，先在共用核心补回归，再复验窗口行为。

查看 [Phase 0–6 实施与验收手册](phases.md)，了解并行分工、测试用例和每个阶段的通过条件。

## 已确定的架构原则

- **第一阶段深度融合。** 聚合 iNT 的应用运行及 Windows 桌面集成能力和 WSM 的系统会话、多进程及图形能力。按职责拆分模块，确保 iOS 和 macOS 调用同一份 Darwin 基础实现。
- **核心采用 Rust 与 C++ 混合架构。** 按模块选择最适合的成熟实现。每项公共能力只维护一份逻辑，另一种语言通过明确的接口复用。
- **融合完成后，WSApple 独立发展。** 新功能、缺陷修复和发布都在 WSApple 中维护。iNT 和 WSM 的原仓库仅作历史参考，保留来源记录和原有许可说明。
- **默认共享系统会话，允许独立运行。** 同一环境的应用默认复用系统服务。用户可单独选择隔离会话。
- **Windows 独立窗口是两端都要支持的体验。** 窗口的呈现方式和应用所连接的会话分别决定。窗口可以独立，后台服务仍可共享。
- **从 Windows 启动应用时按需补齐服务。** 简单应用直接打开。需要更多系统能力时，在后台启动依赖服务，必要时进入完整用户态。Windows 前台只显示所选应用的窗口。
- **同一实例可以在两端无缝切换。** 在同一会话内，应用可以从 Apple 系统界面切换到 Windows 独立窗口，也可以切回。应用进程、未保存的文档和操作状态都保留，同一时刻只在一端显示并接收输入。

## 完整系统如何随服务数扩展

[iOS System Mode 架构提案](phase5a-runtime-design.md)把 Phase 5A 的性能验证放在原版作业策略下进行。以启动请求到首次可验证交互为总时间，沿关键请求追踪等待，同时计量整个会话消耗的 CPU、内存、唤醒和 I/O。先用同一宿主切换采证粒度，查清子任务首次连接的长尾，再决定是否调整 IPC、只读系统卷或宿主构建。独立窗口和 macOS 继续按各自路径验收。

## 模块如何配合

建议按职责划分源码目录。平台适配决定需要哪些系统服务，显示位置决定画面和输入的去向。四种使用场景共用同一套基础运行时。

| 建议模块 | 技术分工 | 职责和边界 |
| --- | --- | --- |
| `apps/` | 沿用 C# 管理器，统一启动入口 | 解析应用、命令行和快捷方式请求 |
| `session/` | Rust | 选择环境、绑定数据目录、按需启动服务和延迟回收 |
| `platforms/ios`、`platforms/macos` | 复用各自的平台代码 | 选择系统库、启动策略和窗口接入方式，判断服务是否就绪 |
| `core/darwin/loader` | C++ | 统一 Mach-O 解析和装载校验，允许平台选择不同架构偏好 |
| `core/darwin/mach`、`process`、`memory` | Rust 为主 | 落实进程、端口、消息和内存规则，按会话与进程隔离状态 |
| `core/darwin/bsd`、`vfs` | 逐项择优合并 | 统一系统调用和文件访问语义，平台提供挂载与访问策略 |
| `engines/` | C++ 与 Rust 适配层 | 保留 Unicorn、Dynarmic 和受支持的 ARM64 原生路径，执行器持有线程执行状态 |
| `graphics/` | C++ 与 Rust | 识别窗口，管理显示目标、合成与输入交接 |
| `host/windows/` | Windows 原生接口 | 管理进程、文件、内存映射、窗口和输入所需的宿主资源 |

建议由入口组装具体实现。核心通过接口使用宿主能力，窗口模块不直接修改 Darwin 进程状态，iOS 与 macOS 适配器互不依赖。

### Rust 与 C++ 如何共用 Mach IPC

两端共用的 [wsapple-ipc](../core/ipc/Cargo.toml) 以 WSM 的 [Rust 通信实现](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/src/ipc/kernel.rs) 为基础，合入 iNT 的按客户端授权、授权撤销和服务重启接管能力。iOS 和 macOS 通过相同的客户端访问各自的会话服务。

```mermaid
flowchart TD
    CPP["C++ 调用方"] -->|进程内版本化 C ABI| CLIENT["Rust 通信客户端"]
    RS["Rust 调用方"] -->|直接调用| CLIENT
    CLIENT <-->|跨进程请求、回复与接收确认| IPC["会话服务 · Mach IPC"]
    IPC -->|接收成功| OK["确认交付"]
    IPC -->|写入失败| ERR["回滚本次授权"]
```

**进程内**　C++ 调用方通过[带版本的 C ABI](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/src/session_ipc.hpp#L109-L121)调用 Rust 客户端。Rust 代码直接调用同一客户端。创建句柄的模块提供对应的释放函数，避免双方重复释放。

**跨进程**　客户端与会话服务通过请求、回复和接收确认通信。[接收方写入客体内存](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/src/ipc.rs#L845-L848)后报告结果。若写入失败，[会话服务撤销此次临时授予的权限](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/src/ipc/kernel.rs#L1238-L1252)。

**资源释放**　接收方可以独立持有[共享内存映射](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/wsm/phase3/bridge.rs#L143-L183)。工作进程退出时清理失效权限，仍有合法引用的映射保留到最后一次释放。

**建议的验收条件**　两个平台的调用记录和构建依赖都指向同一实现。分别验证接收成功、写入失败、接收进程中途退出、服务重启接管和最后一份映射释放。另一个会话中的同名服务在整个过程中应保持可用。

现有 WSM 部分模块仅面向 Windows x64。迁移前要保留 iNT 已有的 Windows ARM64 路径，并单独验证新核心覆盖的架构。

## 从 Windows 打开应用

**启动顺序**　[会话管理器](../session/system/mod.rs)让 `launchd` 以客体 PID 1 先启动。macOS 等待引导端口和三个核心作业，再接入应用。iOS 在 PID 1 创建首个 Mach 任务后发放各应用和服务的独立端点，系统子进程通过私有管道继承引导端口。两端通过 [Phase 3 的公共 IPC 库](phase3.md)访问各自的会话，任务、端口和授权保持隔离。

**建议的启动路径**　同一环境首次启动时先建立最小的系统引导环境，保证系统管理进程能按正确顺序启动。分别记录会话支持哪些服务、哪些服务已经就绪。后续请求只启动缺少的依赖，完整桌面由用户单独打开。

| 请求 | 后台处理建议 | Windows 前台 |
| --- | --- | --- |
| 第一次打开轻量应用 A | 建立会话，启动 A 必需的服务 | A 的窗口 |
| 再打开依赖更多服务的 B | 复用会话，等待新增服务就绪，必要时补齐图形会话 | A 保持原状，B 出现独立窗口 |
| B 的依赖超时或崩溃 | 保留 A 的进程和原连接，给 B 返回具体失败原因 | 仍可编辑 A，只提示 B 启动失败 |

**验收范围**　[会话测试](../integration/phase4.py)覆盖 A 的进程、未保存文字、撤销记录和已有通信连接。原窗口和显示位置交接由图形阶段单独验证。

## 同一应用实例如何切换显示位置

例如，用户在 macOS 桌面编辑一份未保存的文档，随后点击 Windows 中同一应用的快捷方式。Windows 显示原来的文档，macOS 桌面暂时隐藏它。用户在 Windows 继续输入，再切回 macOS 时仍能撤销刚才的输入。iOS 应用在系统界面与 Windows 独立窗口之间切换时遵循同一原则。

**现有约束**　iNT 能[唤回原窗口](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/src/desktop.cpp#L1028-L1084)，但[关闭窗口](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/src/desktop.cpp#L727-L752)会触发应用退出流程。WSM 的[图形呈现](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/src/ipc/kernel/display.rs#L465-L487)目前输出合成后的整屏画面。单独识别一个应用的窗口、附属面板及其输入焦点，仍需做原型验证。

**设计建议**　会话管理器负责维持应用实例。窗口模块负责显示位置和输入焦点。切换显示、关闭窗口、退出应用和结束系统会话各自有独立的操作。

| 阶段 | 窗口模块的职责 | 验收条件 |
| --- | --- | --- |
| 准备切换 | 识别应用窗口和附属对话框，在目标端准备隐藏窗口并等待首帧 | 原端仍能使用，不显示其他应用的内容 |
| 交接 | 暂停原端输入，隐藏原窗口，在目标端显示并交接焦点 | 同一进程继续运行，按键只处理一次，保存对话框仍属于原文档 |
| 切回或失败 | 切回时反向交接。目标端失败时恢复原端，回收临时窗口 | 未保存的文字和撤销记录仍存在，原窗口可以继续操作 |

建议用同一应用的两个文档、一个保存对话框和旁边的另一个应用验证窗口归属。覆盖中文输入法正在组合文字、重复点击快捷方式和目标端创建失败的情况。

### 关闭窗口与移回系统

**点击 × 请求应用正常关闭当前窗口。** 应用按自身规则处理保存、取消和退出。用户选择取消时，窗口和未保存的内容仍留在 Windows。关闭一个窗口不会直接结束整个系统会话。

**另设「移回 macOS」或「移回 iOS」操作。** 用户从窗口菜单切回原系统，继续使用同一应用实例。移回过程保留文档和操作状态，不触发关闭流程。

建议用同一份未保存文档分别验证取消关闭、保存后关闭和移回系统。移回时保留原进程，返回后仍能撤销上一次编辑。

## 已有基础和验证方法

以下记录描述两个源项目导入时的起点。WSApple 的后续固件复测见[各阶段验收记录](phases.md)。

- **iOS**　[iNT 的桌面验证](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/docs/IMPLEMENTATION_STATUS.md#L39)记录了 Calculator 从 Windows 打开和唤回原窗口。[系统启动验证](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/walkthrough.md#L2840)尚未启动 SpringBoard 和 backboardd。
- **macOS**　[WSM 的图形验证](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/README.md#L32)已显示登录画面，进入桌面和注销仍待验证。[无窗口会话](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/docs/phase5-services.md#L32-L40)已查询 LaunchServices 注册库。

本地提交 `7b3585b` 中，`integration/darwin.py` 分别用两个入口运行同一个 ARM64 程序，核对任务端口、输出、退出码 37 和错误架构拒绝行为。后续的 [Phase 2 调用路径](phase2.md#调用路径)与 [Phase 3 调用路径](phase3.md#调用路径)分别记录装载和 IPC 的代码来源。

**装载验证**　含有 arm64、arm64e 两个版本的同一份 Mach-O 文件经过[共用选片函数](../core/macho/slice.hpp)。iOS 优先 arm64，macOS 优先 arm64e。

**故障场景**　`iNT/tools/wsm/phase3/verify.rs` 和 `wsm/tests/phase3_ipc.rs` 已分别覆盖接收进程异常退出时仍有未读消息的情况。建议在此基础上让两个独立会话注册同名普通服务，验证一侧退出后另一侧原有连接仍能收发。

## 会话与应用的关系

同一个用户环境中的应用 A、B 使用各自的 Windows 窗口，默认连接同一组系统服务。应用 C 若显式选择隔离会话，则使用另一组服务。三者使用同一份 Darwin 核心代码。

**建议的职责分配**　由环境管理系统服务的生命周期，应用进程各自管理地址空间和窗口。这样可以沿用 WSM 的多进程能力和 iNT 的桌面体验，关闭第一个应用也不会终止其他应用依赖的服务。

| 运行场景 | 服务连接 | 建议的验收结果 |
| --- | --- | --- |
| 默认打开 A，再打开 B | A、B → 默认会话 | 两个窗口使用同一服务实例 |
| 另开隔离会话运行 C | C → 隔离会话 | 同名服务分别注册，请求到达正确的实例 |
| A 的进程退出 | B → 原来的默认会话 | B 沿用原连接，C 也不受影响 |
| 默认会话的某个服务中断 | A、B 对应的服务暂时不可用 | C 的同名服务仍然可用 |

### 应用会话空闲后延迟回收

窗口关闭后，[iNT 的应用生命周期处理](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/src/display.hpp#L100-L134)仍要等待后台回调。[WSM 会话回收测试](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/tests/phase4_session.rs#L43-L75)覆盖释放会话后工作进程及子进程一并退出的情况。窗口数量本身无法判断能否安全结束会话。

**只对 Windows 自动启动的应用会话延迟回收。** 最后一个应用退出、保存完成且没有后台任务时，才开始计算空闲时间。等待期间若有新请求，取消回收并复用会话。用户主动开启的完整 macOS 或 iOS 环境独立管理。

建议在回收前复查会话是否仍然空闲。若服务已开始退出，新请求等待原会话释放数据目录，再建立新会话。空闲时长可以结合实测启动开销和内存占用确定。

| 验收场景 | 预期行为 |
| --- | --- |
| 最后一个窗口消失，应用还在保存 | 继续等待，保留应用进程 |
| 空闲期内再次启动应用 | 复用原会话，取消倒计时 |
| 空闲超时且仍无新任务 | 释放会话占用的进程、端口和内存，保留持久数据 |
| 用户已进入完整系统 | 由用户管理系统会话的结束时间 |

## 应用数据和临时沙盒

**隔离环境默认独立保存数据，另提供临时沙盒。** 普通 Windows 窗口沿用原环境数据。选择持久隔离环境时，每个环境分别保存自己的文档、偏好和应用状态。用户再次选择同一个环境时可继续使用原有数据。

**临时沙盒仅保留本次运行的数据。** 用户退出后清理该沙盒的临时数据，默认环境和持久隔离环境中的文件保持不变。

- **iNT** 在[应用安装目录](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/ipa.py#L171-L181)下准备文档和偏好目录，启动时通过 [`--home`](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/ipa.py#L767) 交给应用。
- **WSM** 允许[指定可写数据卷](https://github.com/teamCreating/WSApple/blob/ab4bb7d424633ce2716c22c08048eedf0d506222/wsm/src/vfs.rs#L172-L181)，同一套只读系统文件可配合不同的数据目录使用。

建议将只读程序、会话和可写目录分开管理。复用窗口时要核对应用和所属环境。即使应用标识相同，也不能把临时沙盒的请求交给普通环境中已打开的窗口。

**临时数据与延迟回收分开管理。** 建议在最后一个使用者退出后立即停止复用临时环境。待保存流程和后台任务结束，关闭该环境的文件句柄，再清理其专属目录。新一次临时启动分配全新目录，即使旧会话仍处于回收等待期。

| 验收场景 | 退出前 | 再次打开同一应用时 |
| --- | --- | --- |
| 普通环境 | 保存本地笔记 A | 只看到 A |
| 持久隔离环境 | 保存本地笔记 B | 选择原隔离环境后只看到 B |
| 临时沙盒 | 保存本地笔记 C | 新沙盒为空，另外两个环境未出现 C |

测试时关闭云同步，换一个 Windows 工作目录，在回收前和回收后分别重开。先确认每个环境使用指定的数据目录。旧会话的倒计时到期时，新沙盒仍应能读写。另测异常退出后只清理旧沙盒的目录。

## 独立开发与构建

WSApple 已保存 [iNT 的导入历史](https://github.com/teamCreating/WSApple/commit/32c28ac45a40c84d02f4e9d2154d6e185d573d46)和 [WSM 的导入历史](https://github.com/teamCreating/WSApple/commit/ab4bb7d424633ce2716c22c08048eedf0d506222)。本地提交 `7b3585b` 还合入了 iNT 的 `3ac86eb`。

**导入时的版本差异**　`7b3585b` 中的 [WSM](https://github.com/teamCreating/wsm/commit/429c99477066133dc453f884d4fed467cc7fdd5f) 来自 `429c994`。iNT 的 x64 会话桥使用[较早的 WSM 版本](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/wsm/phase3/build.ps1#L16) `875f781`，构建时还会应用 [11 个补丁](https://github.com/A-BenLi06/iNT/blob/3ac86ebe4804bc9d1e4887d0b0be3816868b08f4/tools/wsm/phase3/build.ps1#L49-L60)。直接替换版本可能改变服务授权和重启行为。

**独立构建的范围**　[Phase 3](phase3.md) 将会话桥和原补丁纳入仓内公共实现。iNT x64 与 WSM 共用仓内通信模块，构建时无需下载原项目或应用旧桥补丁。Dynarmic 等第三方依赖继续独立锁定版本。原项目目录名不再决定新模块的归属。

| 构建路径 | 本地提交 `7b3585b` 的情况 | 独立构建目标 |
| --- | --- | --- |
| 单独构建 iNT、WSM | 使用仓内主体源码，WSM 的原生依赖准备跳过原仓归档 | 两个平台都从 WSApple 编译 |
| 完整构建、会话桥与剪贴板打包 | 会话桥下载 `875f781` 并应用补丁 | 使用同一份仓内通信模块及对应源码包 |
| 实验执行器和部分对照测试 | `tools/wsm/sources.lock` 另固定 `96c22ae` | 保留的执行路径与验收用例改用仓内源码 |

**验收建议**　在全新工作目录中只检出 WSApple，不使用旧缓存或两个原仓库，允许获取已锁定的第三方依赖。验证完整构建、应用打包、两端共享测试和保留的实验路径。
