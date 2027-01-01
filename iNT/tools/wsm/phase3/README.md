# 可选 WSM 会话与跨任务 Mach IPC（Windows x64）

在 iNT/ 目录使用 PowerShell 7.3 以上、Visual Studio MSVC x64、Rust 1.90 x86_64-pc-windows-msvc 及 Cargo。只构建 IPC 组件时无需 Dynarmic。下面的命令把会话服务和 DLL 复制到已有宿主旁。

```powershell
pwsh -NoProfile -File tools/wsm/phase3/build.ps1 -RuntimeOnly -OutputDirectory build
```

脚本先执行 `wsapple-ipc` 和桥接库的全部单元测试，包括启动身份、镜像、服务端口和一次性发送权，再构建 DLL 与守护进程。已有 x64 宿主和 `wsm-sessiond.exe` 时，使用 `-Interop` 验证两端互操作。`-ExportSource` 导出的剪贴板源码包包含 `core/abi` 的 Rust、C++ 和常量定义，以便单独重建 VM 与 commpage。

### Windows ARM64 系统启动桥

在 x64 构建机安装 MSVC ARM64 工具和同版本 Rust 的 `aarch64-pc-windows-msvc` 标准库后，从 `iNT` 目录执行：

```powershell
rustup target add aarch64-pc-windows-msvc
pwsh -NoProfile -File tools/wsm/phase3/build.ps1 -BootArm64 -OutputDirectory build/arm64
```

将输出的 `iuwp_phase3.dll` 放到对应 ARM64 宿主旁边。此命令使用静态 CRT，仅构建启动桥，不运行 ARM64 客体测试。系统启动通过进程内内核及继承管道通信，不依赖 x64 会话守护程序。该 DLL 不提供 CPU 执行后端，也不说明已通过 ARM64 真机验收。导出匹配源码时同样传入 `-BootArm64` 和 `-ExportSource`。

### 多服务目录与显式客户端授权

调试协调器可以用 `phase3-sessiond.exe --catalog PATH` 启动目录模式。JSON 中的 `services` 是 `{name, arguments}` 条目数组，`arguments` 是同目录原生 iNT 宿主的参数列表，包含固件、私有数据目录、来宾可执行文件及其参数。目录由可信 Windows 协调器编写。`clients` 是 `{id, services}` 条目数组，为每个客户端入口明确列出可以查询的名称。目录限 16 项服务和 32 个客户端入口。支持空查询授权、多个客户端入口共享同一服务和一个入口查询多个服务。

守护进程在启动管道返回客户端 ID 到会话凭据的 JSON 字典。协调器将对应凭据作为 `WSM_SESSION` 传给授权宿主，并在其 `IUWP_IPC_SERVICES` 中列出要经 WSM 查询的逗号分隔名称。名称列表仅控制路由，权限来自服务端按凭据绑定的授权。普通应用库启动会剥离这些环境变量。监听端凭据只发给各自受管进程。仅能登记自己的名称。已登记服务端口的权利仅限登记与授权查询产生，其他会话端口和一次性回复权仍可按既有 Mach 规则传递。符号 `phase3_named_service` 需要配套更新 DLL 和宿主。

第一个排队请求触发相应服务启动。崩溃时只回收该服务自己的连接，必要时由同名实例重新接收。如果服务启动预算耗尽，撤销该服务端口和后续查询。其他名字保有各自的任务、队列和代次。可信协调器可经标准输入发送一行 `retire 服务名`，撤销该名称、已有发送权和待处理消息并回收对应工作进程。关闭标准输入会回收整个目录的工作进程。旧 `--service` 客户端及剪贴板监督方式仍使用原单行凭据协议。当前授权使用可信启动协调器的会话凭据，未与 Windows 或跨用户凭据绑定。

使用 `tests/named_session.py <sysroot> --catalog` 复测原版 Foundation 的请求与回复、客户授权、撤销和其他服务继续运行。使用 `--on-demand` 复测旧单服务接口。

目录客户端断开时会清除该连接尚未交付的请求，同一授权的其他连接继续可用。协调器发送 `revoke 客户端ID` 时，目录会撤销该客户端的连接授权和未交付请求。如果某项服务已没有任何客户端授权，目录立即撤销这个服务端口并回收工作进程。只要服务仍有一个授权客户端，就继续使用现有工作进程。

### 成组启动已授权的桌面应用

在 Manager 为每个待启动应用的当前安装版本选择「独立进程」剪贴板模式，再以可信 Windows 启动器传入已安装的 Bundle ID。

```powershell
python tools/ipa.py run-pasteboard-group --sysroot .cache/sysroot com.xsxs18.FileManager fr.catnotes.app
```

成组启动适用于 2–16 个不同应用，沿用标准 x64 宿主和安装库。一个监督器在应用请求通用板时按需启动对应的 pasted 工作进程。各工作进程使用独立的服务名、持有者和来宾剪贴板。单独打开应用并选择「独立进程」时，由单服务监督器负责。运行中撤销保存的权限或切换安装版本时，启动器下次检查会撤销相应名称和工作进程。其余应用继续运行。目录的应用和 pasted 工作进程以禁网模式启动。按 Ctrl+C 时，启动器先通过正常的 Win32 窗口关闭流程结束应用，再结束服务监督器。没有窗口或无法在关闭期限内结束的宿主由启动器回收。[Windows 进程组说明](https://learn.microsoft.com/en-us/windows/win32/procthread/process-creation-flags)

### 独立 trustd 的专用会话

新版 x64 宿主在首次受支持的证书评估时启动工作进程。需要同时更新宿主和 DLL。运行 `tests/public_trust.py` 的离线回放时，传入含有原版 trustd 和证书资源的系统目录及已保存的公开证书链。测试核对两个 Windows PID 和 WSM 任务号，连续请求复用同一个服务。无需另启 phase3-sessiond。

[私有管道](../../../../wsm/src/private.rs)和 TCP 连接共用相同的会话帧。`trust.rs` 在工作进程内创建独立的 WSM Kernel，服务任务登记 com.apple.trustd。应用侧的 Client 通过管道接入另一个任务。此会话没有 TCP 监听端口，不读取 WSM_SESSION。桥使用 COPY_SEND 和 MAKE_SEND_ONCE 发出请求，服务以 MOVE_SEND_ONCE 回复。两端检查消息类型、接收端口和发送任务。应用中的异步队列保留客体原始回复权和截止时间。当前只中转原有 ioswine 信任桥支持的内联 op 8，未将客体的完整引导端口空间跨应用共享。

### System Mode 启动端口权

`phase3_boot_root_v3` 创建独立的 System Mode WSM 内核。`phase3_boot_copy_send_v3` 把宿主已持有的普通发送权复制到新任务，随 Windows 进程启动传递专用管道和新任务自己的端口名。`phase3_boot_attach` 校验该任务确实持有发送权。Windows 启动器通过显式句柄列表传递管道，在客体 dyld 启动前安装 bootstrap 端口或继承登记槽。

当登记槽和 bootstrap 指向两个不同的接收端口时，`phase3_boot_copy_send_v4` 在同一把锁下校验两个发送权和子进程的审计身份，再为同一个新任务分配两个独立别名。任一授权失败时，工作进程不取得任何新权利。该版桥提供队列长度查询，宿主可在接收权移交前检查就绪状态并保留待收消息。单端口仍可使用 v3 接口。

24C69 的 runningboardd 在收到应用首条消息之前就会查询新进程的任务名。launchd 成功创建通过前台启动策略的原版应用后，在放行工作线程之前用 `phase3_boot_mark_foreground_v1` 标记该引导授权的初始审计身份。宿主校验 runningboardd 的固件、路径、签名和账户并发布镜像后，才能调用 `phase3_boot_enable_task_name_broker_v1`。私有桥再检查调用者是否为 root xpcproxy 首次换入的服务。

`phase3_boot_foreground_task_v1` 仅返回同一父任务授权的应用任务编号和审计身份，供调用者本地查询 PID 和审计令牌。每次使用时都要核验任务和镜像代数。查询不记录消息送达，不能据此读取签名或建立凭证。任一端换入新镜像或退出都会终止原授权。运行这条前台启动路径须使用配套的私有桥。

另一路只读查询供已核验的 runningboardd 使用。launchd 在放行直接启动的 mobile 工作进程前，用 `phase3_boot_seed_image_v1` 暂存签名和 BSD 信息。工作进程发布镜像时替换暂存信息。xpcproxy 换入应用或扩展时，在通知 NOTE_EXEC 前按新审计代次发布镜像。`phase3_boot_launch_task_v1` 校验同一父任务、角色和 Windows 进程存活状态。代次为零只查询任务编号和身份，读取镜像须提供匹配的非零代次。该查询不会登记收件记录，也不授予进程控制权或额外转发权。

如果应用尚未直接给 runningboardd 发消息，runningboardd 仍可在完整收到同级进程的请求后，通过该请求头携带的一次性回复权回送只读任务名。发送时重新核验请求者与前台应用，限 `COPY_SEND`。普通发送、来自描述符的一次性权利以及部分投递的请求均不适用。一般接收方必须已经直接收到该应用的消息且身份仍有效，否则收到失效名称。

原版 SpringBoard 可能先收到 runningboardd 的回复，再收到前台应用的首条消息。只有已核验 24C69 签名、路径和账户的 SpringBoard 能以直接启动的移动服务身份启用 `phase3_boot_enable_foreground_receiver_v1`。收到上述一次性回复时，`phase3_boot_valid_foreground_reply_v1` 核对三方任务、审计代数、同一父任务、服务角色和两端互相收件记录。通过完整投递后，SpringBoard 能对此名查询 PID 与审计令牌，使用时再次核验。该查询不创建应用观察记录，不授予读取签名、查询任意 PID 或转发的权限。实际收到应用消息后按原有规则处理。

`phase3_boot_statuses` 供 launchd 和独立系统工作进程一次查询同一任务的 1 至 256 个接收端口。按传入顺序返回每个端口的消息数和是否仍有发送权，重复名称保留各自的位置。查询不取走消息，也不改动上一次接收的审计信息。宿主每次轮询重新取样，在实际接收时仍单独读取指定端口。旧库缺少此接口或批量查询失败时，宿主逐项查询。用配套库运行 `build/trust_ports.exe --boot-statuses` 可核对本地与私有管道两种路径。

可选接口 `uint32_t phase3_boot_poll(Task *task, const uint32_t *names, const uint32_t *flags, uint32_t *results, uint32_t count)` 允许在一次只读快照中混合查询同一系统任务的 1 至 256 个名称。按输入顺序，每项写两个 32 位字：标志 0 返回 `[队列长度, 0]`，1 返回 `[队列长度, 是否有发送权]`，2 返回 `[端口类型位图, 0]`。类型与 `phase3_v2_control` 的操作 7 一致，未知名称返回零；队列查询要求接收权。仅当标志 1 的有效接收端没有本地发送权时，才需要搜索其他任务的发送权。成功返回零；空指针、无效数量、未知标志或未获授权均返回非零，不写入结果。旧桥或查询失败时仍可回退到原有接口。

在 System Mode 的消息体中，若复制的发送权在入队前已成为死名，接收方得到 `MACH_PORT_DEAD`，发送方保留原死名引用。宿主处理已观察到的死亡，配套私有桥在队列锁内检查并发发生的死亡。此规则也适用于已经展开的端口数组。未知名称仍会导致整条消息失败，死名不能用作发送目标。使用配套 DLL 运行 `build/trust_ports.exe --service-bootstrap` 可检查带有一次性完成通知的图层提交。

转移接收权时，原任务可能仍持有指向该端口的一次性发送权。宿主在入队前为这些名称逐个建立共享权利，入队成功后保留客体名称并切换到共享队列。失败时静默撤销临时权利，避免产生伪造的 MACH_NOTIFY_SEND_ONCE。重试时重新枚举当前持有的名称。此路径需要配套 DLL 的控制操作 16 至 18。可在仓库根目录运行 `.\build.ps1 -Bridge` 一起构建宿主和私有桥。

宿主创建任务时绑定客体 PID、UID、GID 和审计代数。成功 exec 时，`phase3_boot_exec` 只更新该 worker 已绑定任务的代数。调用通过宿主继承的私有管道传递，TCP 接口拒绝此请求。Mach 审计尾部保留入队时的身份。`phase3_boot_received_audit_v2` 将快照传给宿主，System Mode 需配套更新宿主和 DLL。WSM 传输任务号继续用于连接与端口权利。审计登录会话待实现。

x64 的 `tests/cache.py SystemRoot` 在独立 Windows 子进程验证标准 Mach 请求、一次性回复和退出。凭据夹具通过消息的审计尾部查询子进程签名，核对成功 exec 后旧令牌失效、新令牌可用。

### Hybrid 单服务授权

`phase3_boot_grant_service_v1` 复用发送权复制、任务审计身份和继承管道，并将租约交给受信协调器。应用得到自己的发送权和管道，租约留在协调器。释放租约时复用 WSM 的任务撤销，移除该应用的权利与未投递请求。私有管道在收到撤销后的请求时结束。应用在下一次同步接收轮询或发送权健康检查时感知关闭。其他授权仍通过同一工作进程服务。`build/trust_ports.exe --hybrid-notify` 用配套 DLL 核对等待、空闲和接入前撤销。

完整验证需要先完成[实验宿主构建](../README.md)。

```powershell
pwsh -NoProfile -File tools/wsm/phase3/build.ps1
# 需要复核 WSApple 的 IPC、ABI、MIG、窗口样本时增加 -UpstreamTests
```

## 按需启动单个应用服务

可信启动器通过私有管道运行 `phase3-sessiond.exe --service <服务名> <监听宿主参数…>`。参数原样交给守护进程同目录下的 `iuwp.exe`。服务名使用与宿主相同的 ASCII 范围，不接受 com.apple 命名空间。标准输出第一行是仅供客户端使用的 WSM_SESSION，启动器只向授权客户端传入该值和 IUWP_IPC_SERVICE。请勿记录管道内容。标准错误包含监听进程的诊断和启停 PID，关闭标准输入会结束会话及仍在运行的监听进程。

守护进程在启动监听端之前将自身加入一个私有 Windows 作业对象，启用 `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`。作业句柄仅由守护进程持有，监听端从创建时起即属于该作业。若作业创建或加入失败，启动器不会收到就绪信号。独立客户端不加入此作业。传输断开时，宿主停止轮询失效会话，清理远程权利并保留本地接收权。单个 Mach 请求错误不会触发整条连接的清理。

[服务监管器](../../../../wsm/src/session/managed.rs) 复用 WSM 的认证、任务空间和条件变量。服务端单独使用另一个认证入口，两者共享一个内核。普通客户端的 Publish、CheckIn 和无关名称查询由内核拒绝。仅当保留的服务队列有消息且当前没有监听进程时，`managed.rs` 才启动一个工作进程。对同一未消费消息最多启动三次，连续三次短时异常退出也会终止监督。当前按入口分配角色，不验证程序签名，不提供完整沙箱。不要把监听端的参数交给客体控制。

## 接入与边界

- 两个宿主均链接仓内 [wsapple-ipc](../../../../core/ipc/Cargo.toml)。内核在消息入队时记录会话任务号，接收成功并确认后才交给 C ABI。请同步更新 DLL 与守护进程。[Phase 3 手册](../../../../docs/phase3.md)列出补丁迁移与回归。
- [服务目录](../../../../wsm/src/ipc/kernel/catalog.rs) 在同一 WSM 内核中增加原子 CheckIn。守护进程可用 `IUWP_KEEP_SERVICE` 指定一个完全匹配的服务名。接收任务断开时，若仍有其他任务，守护进程暂存该服务的接收权和原队列。其他端口正常销毁，显式销毁服务端口不触发保留。重复登记和携带同一端口别名的接管请求会失败。最后一个任务离开时递归释放队列和在途权利。该功能要求宿主、DLL、sessiond 一同更新。服务名限制不验证新监听者的身份，只能在互信的专用会话内使用。
- 每次运行由 Session 启动服务，Session::configure 为子宿主传入临时 WSM_SESSION。宿主按 IUWP_IPC_SERVICE 精确匹配服务。独立剪贴板模式额外将 com.apple.pasteboard.pasted 的查询映射到 org.iuwp.private-pasted，监听进程只能登记后者。不要将会话参数写入命令行或日志。服务名限 127 字节以内的 ASCII 字母、数字、点、连字符和下划线，排除 com.apple 系统服务和宿主显示服务。仅限可信程序。共享会话不提供不可信包的隔离边界。
- 复用 iUWP 的 launchd check-in、lookup、mach_msg、mach_msg2、端口集、kqueue、接收超时和 MIG 连接归属检查。各进程独立分配客体端口名，WSM 处理跨任务权利与传输。服务端通过消息获得连接的接收权，客户端保留发送权。常规本地消息沿用原本的队列。支持普通内联消息、一次性回复和 XPC 握手的端口描述符。共享端口每 3 毫秒非阻塞轮询，非零发送超时由 WSM 处理。暂未覆盖完整通知语义或 Windows ARM64。
- 自带 echo.c 不使用私有 SVC。它通过任务特殊端口获取 bootstrap，发送 ioswine 格式的注册和查找字典，跨进程交换不同长度的消息，校验私有回环、端口类型、发送者和一次性权利消费。Unicorn 和 Dynarmic 各自承担服务端及客户端角色。verify.exe 还会等待未读的跨进程消息同时持有 OOL 映射与接收权，再强制结束服务端。客体经端口集接收一次 MACH_NOTIFY_DEAD_NAME，查询未订阅的转移端口并复用取消订阅时取回的一次性回复权。验证器检查任务、端口、消息、映射和等待者计数回到基线，并核对 sessiond 句柄数没有增加。
- 服务目录 在托管服务断开或销毁时更新实例编号。剪贴板快捷键首次授权时允许服务尚未启动，执行传输时要求同一实例持有接收权。请同时重建宿主、DLL 和守护进程。
- 消息队列 用 WSM Packet 携带 mach_msg2 的辅助向量，校验 8 到 1024 字节的长度和保留字段。宿主与桥通过 phase3_v3_message 传递向量，需配套更新。VM_COPY 内存项通过 WSM OOL 快照传输，接收端重建本地内存项和原始保护位，不向客体暴露内部标志。每个内存项在传输时额外占用 4 字节描述符空间，仍受 64 KiB 消息上限约束。
- 跨任务 OOL 每条消息最多 16 MiB，最多 64 个非空区段。先校验客体地址和权限，再将内容快照到 WSM 的 SharedMapping，提交成功后才按 deallocate 标志释放源页。接收方直接映射完整页区段，非整页长度则复制到独立的零填充页。映射按客体内存预算分配，只允许读写，支持部分解除映射。普通 OOL 不暴露发送方原始内存，也不保留其页内偏移。echo.c 检查 16 MiB 逐页内容、失败回滚、源端隔离、17 字节尾页和回收。
- DLL 暂存区初始 R、最大 RW。原 probe_map 将上限设为当前权限，直接切换新版 VM 会阻止合法的 R→RW。实验 CPU 桥也由仓内源码构建，独立测试权限变化。
- WSApple 的跨进程测试在相同服务名称下验证两套会话互不影响，并检查强退死亡通知与系统句柄回收。

WSM 及本组件采用 GPL-3.0-only。Cargo.lock 固定 IPC 层依赖。剪贴板源码包随附实际解析的 Windows 依赖清单及对应许可。分发时需保留相应许可、声明和 GPL 对应源码。CPU 宿主相关依赖沿用[原实验说明](../README.md)。

### System Mode 服务代理

宿主核对 PID 1、启动类别、固定路径、平台信任和 xpcproxy 权限后，用 `phase3_boot_copy_proxy_v1` 授予代理一次降权机会。私有管道的 `phase3_boot_drop_ids_v1` 在内核锁内先改主组再改用户，仅接受 mobile 501、_logd 272 和下表账户的同号组合。补充组由宿主检查。半途不能 exec，完成降权或执行新镜像后授权失效。普通子进程、Hybrid 和公共接口都没有这项授权。

下列代理降权后只能以系统服务方式执行对应的已验证镜像，且须满足原有平台签名和启动约束。附属组只校验客体实际请求的成员，不自动授予。

| 账户 | UID 和主组 | 可选附属组 | 执行路径 | 签名标识 |
| --- | --- | --- | --- | --- |
| _installd | 33 | 299 | `/usr/libexec/installd` | `com.apple.installd` |
| _distnote | 241 | 无 | `/usr/sbin/distnoted` | `com.apple.distnoted` |
| _timed | 266 | 250、281、299 | `/usr/libexec/timed` | `com.apple.timed` |
| _securityd | 64 | 250、299 | `/usr/libexec/securityd` | `com.apple.securityd` |
| _iconservices | 276 | 299 | `/System/Library/CoreServices/iconservicesagent` | `com.apple.iconservicesagent` |
| _analyticsd | 263 | 250、299 | `/System/Library/PrivateFrameworks/CoreAnalytics.framework/Support/analyticsd` | `com.apple.analyticsd` |

只在系统代理请求 64 时使用 _securityd 规则。固件选择 mobile 时保留原规则。_trustd 282 仍禁用。

代理在同一个任务中可将已注册的发送权同时用作 bootstrap 端口。宿主保留一个端口名及两个槽引用，最后一个槽释放后才归还底层权利。配套 DLL 与宿主构建后可用 `build/trust_ports.exe --service-bootstrap` 验证。

### 受信服务的签名查询

同一 PID 1 直接启动的原版服务可查询已交付消息发送者的签名快照。只有已验证的平台服务才在私有通道发布当前镜像的标志、标识符和 DER 权限。代理阶段不发布，单个版本只能发布一次。WSM 核对已接收消息的发送任务、版本和父任务，宿主还核对交给客体的完整审计令牌。任一方 exec 或退出后旧关联失效。普通 csops、Hybrid 和公共 IPC 没有新增权限。

### 显式传递受限任务名

QuartzCore 创建远程上下文时，客户端会显式发送自己的任务名。已发布签名镜像的 System Mode 工作者可通过 COPY_SEND 或 MOVE_SEND 传递本任务的受限名称。私有通道用零长 OOL 的填充字节 0x42 标记该描述符。普通客体 OOL 的填充字节在发送前清零。接收者仅在取出消息时，使用 WSM 提供的发送者审计记录和有效镜像建立本地名称。

持有者可通过 pid_for_task 和 TASK_AUDIT_TOKEN 查询这一发送者。非 root 进程仍不能按 PID 主动取得对方的任务名。此端口不授予控制任务、读写内存或向第三方转交的权限。短接收丢弃消息时不创建该权利。

### 导出接收权后再取得本地发送权

系统进程在第一次共享回调端口后，仍可通过 `mach_port_insert_right` 或本地消息取得该端口的发送权。向另一进程发送时，iNT 先核对本地引用数及接收权。若对应的 WSM 名称只有接收权，在本次入队期间为同一端口补一个发送引用。超时、失败及等待重试时释放临时引用。成功移动接收权后，仅当发送方仍有发送引用时保留对应的跨任务名称。

`build/trust_ports.exe --service-bootstrap` 覆盖这两种来源、满队列、复制与移动发送权，以及同一消息转移收发权。跟踪中的 `ipc=local-send-mirrors` 仅记录本次补充的引用数和入队结果，不输出端口名称及消息内容。

### 系统任务间传递图层的只读文件映射

在系统数据卷中，QuartzCore 会把只读的 `MAP_SHARED` 文件视图交给 `mach_make_memory_entry_64`。对权限 `0x500001`，源范围从文件首字节开始，向上取整到 16 KiB 页后必须连续、同源且完整落在视图和文件内。允许只传较大文件的前几页。宿主使用映射保留的只读句柄，不按文件名重新打开。

`file-reader.patch` 和 `phase3_file_section` 通过私有描述符 `0x4d` 交付只读文件节，沿用 16 MiB 上限。接收方取得独立引用，原有写入者的更新对其可见。当前与最大权限均只读，拒绝转发、截取已交付的映射或回退到普通 OOL 快照。宿主、DLL 和 sessiond 需配套构建。在 iNT 目录运行 `./.venv/Scripts/python.exe -B tests/cache.py -k boot_inherits_bootstrap_file_reader` 检查映射边界、权限和生命周期。

### 系统任务间传递 IOSurface

已发布映像的 System Mode 工作者可在 IOCoreSurfaceRoot 连接上通过方法 35 取得本地表面的发送权。当前只支持选项 0 和单层线性 BGRA 或 `w30r`，直接送显只接受 BGRA。发送者必须持有该名称，接收方通过方法 34 使用已交付的名称建立本地映射。同一启动会话内共享表面的编号跨任务保持一致。每个任务仍需持有自己的映射才能用该编号访问表面。

私有通道用 OOL 填充字节 0x45 标记整页共享区。首个 16 KiB 页保存宿主校验的布局和互斥锁，其后是客体状态页和像素页。整个区域上限为 16 MiB，客体只能映射后两部分。接收方不能再跨任务转发，普通内存映射也不能使用此发送权。调用 `build/trust_ports.exe --service-bootstrap` 可验证短接收、跨任务读写和锁、重复查找及释放。异常终止持锁进程后的锁恢复仍未实现。

### 系统数据卷的匿名临时文件

使用 `--expanded-services --temp-fileports` 校验配套的 DLL 和 sessiond。启动管理器在子进程恢复运行前按 PID 和审计代次绑定一次工作进程引用。PROCESS_DUP_HANDLE 用于文件端口，SYNCHRONIZE 用于只读查询时检查工作进程是否已退出。

已验证的平台进程可导出系统数据卷上已解除链接的普通读写文件。受保护、追加和非阻塞描述符不在支持范围内。WSM 令排队中的发送权保留同一个打开文件，导入方获得带 CLOEXEC 的描述符，共享当前位置。没有客体可见的原生句柄或可重开的路径。旧版 DLL 无此接口。

用 `trust_ports.exe --service-bootstrap` 核对输出 `Live temporary fileport retained the queued handle and shared offset`。该用例检查错误代次、重复绑定、原描述符提前关闭、释放发送权和最后一个引用关闭。另用 `native_memory.exe` 验证删除前后与受保护描述符的差异。

### 系统数据卷的只读文件

使用 `--expanded-services --data-fileports` 选择同时支持匿名文件和具名只读文件的桥。具名文件沿用原生只读权限，WSM 保存的客体路径仅供描述符元数据使用。仅元数据、受保护、追加和非阻塞文件不支持这种导出。运行 `trust_ports.exe --service-bootstrap` 核对输出 `Live data reader fileport preserves read-only access`，其中包括写入拒绝和端口类型隔离。

### 系统数据目录的文件端口

已验证的平台进程可将只读打开且无保护标记的系统数据目录转换为文件端口。桥接使用标记 0x55 的单页快照，仅传递客体路径、卷标识、文件 ID 和创建时间。该端口不能映射为客体内存。接收进程用自己的权限重新打开目录，禁止跟随链接，核对身份后返回设有 CLOEXEC 的新描述符。目录改名或被替换会导致导入失败，目录游标不共享。

运行 `trust_ports.exe --service-bootstrap` 验证 `directory fileport transfer passed`，另用 `native_memory.exe` 验证权限变化、相对路径和文件标识检查。

### NECP 策略会话的文件端口

第 30 轮起可使用 `--expanded-services --send-possible` 选择带策略会话和远端可写通知的桥。旧版 `--policy-fileports` 仍固定第 26 至 29 轮的文件组合。新桥的 `phase3_boot_poll` 字段 3 返回本任务的权利类型及是否可发送，不返回远端队列长度。发送方以同步值 0 订阅消息 66 后，带 MACH_SEND_NOTIFY 的重试若遇到队满超时，就启用该请求。下一次观察到可写时发出一次通知。可用 `trust_ports.exe --service-bootstrap` 的 `Delayed send-possible notification after remote listener drain passed` 输出核对。

启用 `--expanded-services --policy-fileports` 时，回归脚本单独核对配套 DLL 和 sessiond 的哈希。桥导出 `phase3_boot_necp_policy_v1`，用私有标记 0x53 转交一个宿主管理的共享页。旧桥只能使用进程内策略对象。普通客体 OOL 消息的标记在发送时会被清除。

只有签名和信任缓存均已核验、具有 `com.apple.private.necp.policies` 的系统进程才能创建会话和转换文件端口。会话保存优先级、锁定进程 PID 和审计版本。接收者不能把这一页映射到客体地址空间，也不能把导入的会话再次跨任务转发。

动作 1 至 6 在共享页内管理待应用和已应用的客体策略，每张表最多 64 条、7552 字节。动作 4 提交当前快照。实现只校验外层 TLV 格式并保留原始内容，不对流量求值，也不修改 Windows 网络策略。持锁进程异常退出后的恢复尚未实现。

运行 `trust_ports.exe --service-bootstrap` 时，应确认输出含 `Live policy fileport survives transfer and send-right release`，旧桥会跳过这项测试。另用 `native_memory.exe` 验证锁定、关闭、重新导入和拒绝无权限的调用。

第 61 轮候选使用 --expanded-services --send-watch。导出 phase3_boot_send_watch_v1 的桥额外支持字段 0x103。第二个字为 1 表示可写，2 表示队列满且已登记一次性唤醒，0 表示不可写且没有确认登记。字段 3 仍只读。唤醒会触发复查，只有复查可写才尝试投递 66。registered 累计成功登记的查询行数，含重复查询。该组合把路由记录单独写到证据目录 boot-routes.log，避免打断 launchd 的多段启动记录。
