# Phase 5 交接记录 3（黑屏与输入闭环、Aqua 会话突破与收尾待修项）

更新于 2026-12-20。承接[第一份交接记录](phase5-handoff.md)与[第二份交接记录](phase5-handoff-2.md)，整理自 Codex 会话 `01a28e49-32ee-7eb2-9882-4436ec6289a3`（含协作子代理 `Kant`、`Noether`、`Newton`，运行至 2026-12-20 04:25 因上游接口 `403 Forbidden: insufficient balance` 中断）。工作区为 Windows x64 上的 `E:\wsm`，客体为本地官方 macOS 27.3（26C62，j313ap）。**Phase 5 尚未完成**，验收依据仍为[路线图 Phase 5](07-roadmap.md#phase-5系统服务显示输出hid-输入与图形登录)。

**一句话现状**：原生宿主窗口 **`WSM — macOS` 黑屏与键鼠无响应均已彻底修复并完成前台目视核验**；临时测试账户 `wsmtest`（UID 501）已跑通 PAM 口令认证、`setaudit_addr` 会话切换并成功拉起 `gui/501` Aqua 会话（`UserEventAgent-Aqua`、`WindowManager`、`Dock`、`SystemUIServer`、`Finder`）。当前停在**登录后黑底转圈（Aqua 桌面尚未就绪）**，且 `login15` 暴露出两个已在中断前精确定位的内核接口缺口：**缺失 MIG `3215`（`mach_port_extract_right`）导致 `loginwindow` 在销毁登录窗口 `CAContext` 时断言崩溃**，以及 **BSD syscall `520`（`terminate_with_payload`）误杀调用者导致 `launchd` 执行 `Fast logout` 时自杀退出**。

---

## 一、Phase 5 验收清单最新状态

| 验收项 | 通过条件 | 当前证据与结论 |
|---|---|---|
| 1. 完整系统服务集 | 使用固件原始清单和启动策略，核对注册、运行或未启动原因，触发按需服务并验证响应。 | **此前已通过，待最终全量回归**。注意本轮仅对 `WSM_GRAPHICS_PROBE=1` 增加了 `LaunchAgents` 白名单过滤以控制 Aqua 内存峰值，完整服务测试仍走 `Unfiltered` 原始配置，收尾时需串行复跑确认。 |
| 2. 网络配置 | 通过 `configd` 和 SystemConfiguration 读写接口、地址、DNS 并验证订阅通知。 | **此前已通过，待最终回归**。 |
| 3. 目录认证 | 通过 `opendirectoryd` 查询用户与组，正确密码通过、错误密码拒绝。 | **已通过**。除 `dscl` 独立测试外，本轮图形登录已走通 `authorizationhost` → `pam_opendirectory.so.2` 随机口令认证。 |
| 4. `launchctl print` | 同一会话执行 `launchctl print system` 与 `launchctl print system/com.apple.notifyd`，核对退出码、状态与 PID。 | **此前已通过，待最终回归**。 |
| 首帧来源与稳定登录画面 | 记录加速器匹配、RGFX、`reims-vgpu`、`SwapEnd`、DXGI 首帧，稳定显示真实登录界面并经前台目视确认。 | **已通过登录页验证**。无临时探针冷启动 `frame90.log` 首帧后约 411s 呈现完整登录页，末尾连续 499 帧（约 189s）满足广域非黑内容判据；多次前台目视确认金门大桥壁纸、时钟、`WSM Test` 头像与密码框（见 [lock-screen.png](images/lock-screen.png) 与 `target/phase5/frame90-frames/login.png`）。 |
| 客体光标实时跟随 | 移动鼠标时客体光标位置实时同步。 | **已通过登录页实测**。[tests/common/cursor.rs](../tests/common/cursor.rs) 沿 6 个不重复坐标测量 `WM_MOUSEMOVE` 到客体 `SwapEnd` 光标层更新延迟：`login9` 中位数 `30.56 ms`（最大 `54.17 ms`），`login10` 中位数 `22.26 ms`（最大 `43.55 ms`），`login15` 中位数 `19.99 ms`（最大 `70.22 ms`）。 |
| 5. 端到端图形登录与注销 | 在 Windows 窗口用键鼠操作真实 `loginwindow` 登录测试用户，确认进入用户图形会话并可见可用桌面，注销后返回可交互登录界面。 | **进行中（未通过）**。密码框输入圆点与退格已目视确认（`target/phase5/login9-frames/controls.png`）；提交随机口令后 `gui/501` 已建立并连续观测到同一 UID 501 Aqua 进程，但**屏幕仍停在黑底加载转圈，尚未进入可见 Aqua 桌面，也尚未完成会话注销与返回可交互登录页**。 |

---

## 二、本轮已解决的核心问题（含对交接记录 2 的修正）

> **对[交接记录 2](phase5-handoff-2.md) 旧推论的修正**：`frame76`–`frame80` 抓包与反汇编证实，交接记录 2 根据 `distnoted` 推断“`SecurityAgent` 已调用 `makeKeyAndOrderFront`、`SLSTxn #2` 已含 `OrderWindow` 但被 WindowServer 门控拦截”不成立——当时 384B 的 `SLSTxn #2` 仅含标签、位移、960×540 形状与层级，**根本没有发出 `OrderWindow`**。登录界面黑屏与后续登录受阻实际由以下 6 项底层缺口依次造成，均已在本轮修复：

1. **`libdispatch` 事件管理线程 QoS 丢失导致定时器永不注册（已入提交 `429c994`）**
   - 位置：[src/runtime/events.rs](../src/runtime/events.rs)、[src/runtime/threads.rs](../src/runtime/threads.rs)、[tests/phase4_threads.rs](../tests/phase4_threads.rs)。
   - 根因：`take_workq_event` 丢弃了事件 QoS，工作队列唤醒恒按普通线程处理而未向 `0x02000000` manager 请求传递 `WQ_EVENT_MANAGER (0x100000)`，导致全局 `libdispatch` manager 的 `EVFILT_USER` 唤醒被空耗，`EVFILT_TIMER` 永不注册（连带使 `launchd` 3 秒节流无法解禁）。
2. **`LoginUIKit` 查询桌面壁纸卷阻塞在缺失的 `storagekitd` / `IOPMrootDomain`（已入提交 `429c994`）**
   - 位置：[src/runtime/boot.rs](../src/runtime/boot.rs)、[src/runtime/mach/iokit.rs](../src/runtime/mach/iokit.rs)、[src/runtime/mach/iokit/registry.rs](../src/runtime/mach/iokit/registry.rs)、[tests/phase5_iokit.rs](../tests/phase5_iokit.rs)。
   - 根因：`SecurityAgent` 在 `prepareWindows` 阶段调用 `LUI2DesktopImageForGUID → SKManager` 同步等待 `storagekitd` 与 `diskarbitrationd`，而 `diskarbitrationd` 因 IOKit 注册表缺少 `IOPower:/IOPowerConnection/IOPMrootDomain` 以退出码 `70` 退出。补齐服务与电源根节点后，`SecurityAgent` 首次真正发出含 `0x5d OrderWindowGroupFrontConditionally` 的 476B `40002` 提交。
3. **黑屏最终根因：`mach_make_memory_entry_64` 拒绝 `MAP_MEM_USE_DATA_ADDR` 及 OOL 虚拟复制语义（已入提交 `429c994`）**
   - 位置：[src/runtime/mach.rs](../src/runtime/mach.rs)、[src/ipc.rs](../src/ipc.rs)、[tests/phase3_ipc.rs](../tests/phase3_ipc.rs)、[tests/phase5_memory_entry.rs](../tests/phase5_memory_entry.rs)。
   - 根因：QuartzCore 通过 `MAP_MEM_USE_DATA_ADDR` 共享图层缓冲，旧实现拒绝该标志且未处理页内偏移与 `VM_FLAGS_RETURN_DATA_ADDR`，导致 `WindowServer` 解码图层时收到空 Shmem 端口中止渲染，登录窗口根图层为空；同时已将 `MACH_MSG_VIRTUAL_COPY` 修正为发送时快照，显式共享统一经 memory entry + `mach_vm_map` 完成。修复后 `WSM — macOS` 原生窗口稳定显示完整锁屏界面。
4. **键盘与点击无响应：`mach_port_set_attributes`（MIG `3218`）不支持 44 字节接收端属性（工作区未提交）**
   - 位置：[src/runtime/mach.rs](../src/runtime/mach.rs#L313-L316)、[src/runtime/mach.rs](../src/runtime/mach.rs#L646-L655)、[src/ipc/kernel.rs](../src/ipc/kernel.rs#L1036-L1049)、[tests/phase5_identity.rs](../tests/phase5_identity.rs#L45-L73)。
   - 根因：`WindowServer` 已正常将 HID 事件转为 NX 事件并投递，但客户端 `HIToolbox` 初始化事件端口时调用 44 字节（`count=0`）的 MIG `3218` 设置 flavor `5`/`6`（`MACH_PORT_IMPORTANCE_RECEIVER` / `MACH_PORT_DENAP_RECEIVER`）。旧实现固定要求 48 字节且仅接受 flavor `1`，导致 `CFMachPortCreateRunLoopSource` 未建立、`SecurityAgent` 事件端口未加入端口集。按 XNU 语义补齐接收权校验、底层端口 `importance_donation` 位（`status[9] & 0x8`）并拒绝内核/定时器端口后，点击聚焦、密码框圆点输入和退格全部恢复响应。
5. **新可写卷缺少 `/etc/pam.d` 导致 `authorizationhost` 认证失败（工作区未提交）**
   - 位置：[src/vfs.rs](../src/vfs.rs#L172-L240)、[src/vfs.rs](../src/vfs.rs#L1020-L1120)。
   - 根因：固件 `rootfs` 中 `/etc → private/etc` 下不含 `pam.d`，原始 PAM 策略位于 `/System/Library/Templates/Data/private/etc/pam.d`。已在 `GuestVfs` 实现原路径优先的只读 PAM 模板投影（共 27 个节点，统一 `stat`、目录枚举、符号链接和稳定 inode 反查，不暴露模板中其他 `/etc` 文件），`authorizationhost` 成功读取 `/private/etc/pam.d/authorization` 并加载 `pam_opendirectory.so.2` 通过口令校验。
6. **认证通过后 `loginwindow` 以退出码 `229` 退出：缺失 `kern.hostid` 与 `auditon(A_GETCOND)`（工作区未提交）**
   - 位置：[src/runtime.rs](../src/runtime.rs#L1267-L1286)、[src/runtime.rs](../src/runtime.rs#L2060-L2062)、[src/runtime.rs](../src/runtime.rs#L2290)、[tests/phase5_audit.rs](../tests/phase5_audit.rs)。
   - 根因：`-[LoginApp continueAuthPluginRequest] → setAuditInfo` 依次调用 `au_get_state`（syscall `351` `auditon`，`A_GETCOND=37` / `A_OLDGETCOND=20`）与 `audit_set_terminal_id_ex`（查询 `sysctl` `[1, 11]` `kern.hostid` 作为控制台终端地址）。旧代码对两者分别返回 `EINVAL` 与 `ENOENT`，导致 `setAuditInfo` 返回负数并直接触发 `immediateLoginWindowExit: 229`。按 XNU 补齐 `kern.hostid = 0` 与 `AUC_NOAUDIT = 2`（含 root 权限、4/8 字节长度校验及 copyout 失败返回 `ENOSYS`）后，`login14` / `login15` 成功执行 `setaudit_addr(auid=501, asid=100003, flags=0x4030)` 并创建 `gui/501` Aqua 域。
7. **Aqua 内存峰值控制与宿主窗口工作区自适应缩放（工作区未提交）**
   - 位置：[src/runtime/boot.rs](../src/runtime/boot.rs#L35-L74)、[crates/wsm-display/src/lib.rs](../crates/wsm-display/src/lib.rs#L102-L207)。
   - 说明：`login14` 进入 `gui/501` 后拉起约 90 个客体进程（含大量 iCloud / Siri / 通话后台代理），宿主可用物理内存一度降至 ~320 MB；在 `boot.rs` 仅针对 `GraphicsProbe` 增加 `GRAPHICS_AGENTS` 白名单（并放行注销所需的 `com.apple.sessionlogoutd` 与 `com.apple.coreservices.appleevents`）后，`login15` 客体进程数降至约 50 个。同时 `wsm-display` 按当前显示器工作区（扣除任务栏与窗口边框）等比缩放客户区并以 `SWP_NOACTIVATE` 显示，避免任务栏遮挡底部控件或抢夺用户焦点。

---

## 三、中断前最新定位的两个精确缺陷（P0 接手即修）

在 `target/phase5/login15.log` 中，`wsmtest` 提交口令后已于 `344.8s`、`384.9s`、`424.9s` 连续三次确认 `gui/501` 下 `com.apple.UserEventAgent-Aqua`（PID 199，UID 501，ASID 100003）运行，且 `WindowManager`、`Dock`、`ControlCenter`、`SystemUIServer`、`Finder` 均已启动；随后在 `50468` 行发生 `loginwindow` 崩溃与 `launchd` 退出。主代理与子代理在中断前已反汇编查清全部因果链：

### 1. 缺失 MIG `3215`（`mach_port_extract_right`）导致 `loginwindow` 断言崩溃

- **日志证据**（`login15.log:50468–50490`）：
  - `loginwindow`（PID 130）异常退出（`status=None`），紧接 `wsm child error: guest exception code=8 at pc=0x180621570 insn=0xd4200020`（`brk #1`）。
  - 回溯符号链：`___abort` ← `_err` ← `CA::Context::commit_transaction`（`0x18e0d9c74`，断言字符串 `commit_transaction CAContextInternal.mm:4066 scheduled`）← `CA::Transaction::commit` ← `CA::Transaction::pop` ← `-[CAContext dealloc]` ← `__CGSWindowFinalize` ← `_SLSDeviceDestroy` ← `_SLSTransactionWaitSource`。
- **精确根因（子代理 `Kant` 反汇编确认）**：
  - `loginwindow` 在移交 Aqua 会话后销毁登录窗口及其 `CAContext`，析构提交事务时 `0x18e0d8804` 先调 `_mach_port_allocate` 分配接收端口，随后 `0x18e1edd70`（`encode_port_make_once`）调用 `libsystem_kernel.dylib!_mach_port_extract_right`（`0x180553080`），传入 `msgt_name = 0x15`（`21 = MACH_MSG_TYPE_MAKE_SEND_ONCE`）。
  - `_mach_port_extract_right` 发送 **MIG `3215`（`0xc8f`）**，请求长度 `0x28`（`40` 字节），期望收到 `msgh_id = 3315`（`0xcf3`）、长度 `0x28`（`40` 字节）的复杂消息（1 个 port descriptor）。
  - 当前 [src/runtime/mach.rs](../src/runtime/mach.rs#L307-L325) 与 `mig_call`（L617–L655）**未实现 `3215`**，返回 `MIG_BAD_ID (-303)`，`encode_port_make_once` 返回 `0`，触发 `0x18e0d881c: tbz w0, #0, #0x18e0d9c54` 断言中止。
- **修复方案**：
  1. 在 [src/runtime/mach.rs](../src/runtime/mach.rs) 的 `request_size` 中将 `3215` 设为 `40` 字节；`mig_call` 新增 `3215` 分支，读取 `name = w(32)`、`disposition = w(36)`。
  2. 在 [src/ipc.rs](../src/ipc.rs) / [src/ipc/kernel.rs](../src/ipc/kernel.rs) 新增 `Extract(u32, u32)`（或等价请求）：校验 `disposition` 属于 `16..=21`，调用现有 `Space::take(name, disposition)`（[src/ipc/kernel.rs](../src/ipc/kernel.rs#L276-L309)）取出 `Transfer { id, kind }`，当 `disposition == 20`（`MACH_MSG_TYPE_MAKE_SEND`）时递增目标端口 `make_send_count`（与 `Request::Insert` L1113–L1117 保持一致），再调用 `Space::grant(transfer)` 授予当前任务并返回 `(extracted_name, transfer.kind)`。注意事务原子性（先 `take` 成功后 `grant`）。
  3. 用现有 `Reply::Port(extracted_name, kind)`（[src/runtime/mach.rs](../src/runtime/mach.rs#L409-L413)）编码回包——其布局恰好为 24B 复杂头 + `count=1` + 12B port descriptor = `40` 字节，偏移 `+28` 为端口名、`+38` 为 `kind`（`16`/`17`/`18`），与 `0x180553194–0x1805531d0` 的客户端解包逻辑完全一致。

### 2. BSD syscall `520`（`terminate_with_payload`）误杀调用者导致 PID 1 `launchd` 自杀

- **日志证据**（`login15.log:50609–50636`）：
  - `loginwindow` 异常退出后，`launchd`（PID 1）触发快速注销清理会话进程，调用 syscall `520` 打印 `[wsm] guest abort_with_payload(ns=0x7, code=0x7): Fast logout`，紧接着 `launchd` 自身退出，导致 [tests/phase5_graphics.rs](../tests/phase5_graphics.rs#L356) 断言 `launchd exited` 失败。
- **精确根因（子代理 `Newton` 对照 XNU `bsd/kern/kern_sig.c` 确认）**：
  - [src/runtime.rs](../src/runtime.rs#L1210-L1233) 将 `520`（`terminate_with_payload`）与 `521`（`abort_with_payload`）合并，无条件执行 `return Ok(Some(134))` 退出当前调用进程。
  - 真实 XNU 语义中，`521` 终止调用者自身；而 `520` 原型为 `terminate_with_payload(int pid, uint32_t reason_namespace, uint64_t reason_code, void *payload, uint32_t payload_size, const char *reason_string, uint64_t reason_flags)`，其 `a0` 为 `target_pid as i32`：
    - `target_pid <= 0` 返回 `EINVAL`；目标客体进程不存在返回 `ESRCH`；
    - 权限校验（`cansignal_nomac`）：任何进程不得向 PID 1（`launchd`）发送信号（返回 `EPERM`）；调用者等于目标、`euid == 0`（root），或调用者 `ruid`/`euid` 匹配目标 `ruid`/`svuid` 时允许，否则返回 `EPERM`；
    - 若 `target_pid == self.ipc.pid()`，终止当前进程；若为其他客体进程，向**同一会话内的该目标客体进程**投递不可捕获的 `SIGKILL` 终止请求，并对当前调用者返回 `0`（`self.set_bsd_ok(0)`）。
- **修复注意点**：
  - 严禁对未经会话核验的任意整数调用宿主 Windows `TerminateProcess`。终止标记应保存在 `wsm-sessiond` 的会话 `Task` 状态中并唤醒阻塞等待（Mach `receive`、信号量、`kqueue`/线程等待与执行切片边界），让目标 worker 干净退出。
  - 注意 `sys_wait4` 对被信号终止子进程的状态编码（Darwin `WTERMSIG` 为低 7 位 `9 = SIGKILL`，区别于正常 `exit(code)` 的 `(code & 0xff) << 8`），避免 `launchd` 将被杀进程误判为正常退出或 `exit(134)`。

---

## 四、当前工作区与本机状态

### 1. Git 提交与未提交修改清单

当前分支在 `5dc94d4` 之上已有 1 个提交 `429c994`（含黑屏修复、workq QoS、`storagekitd` / `IOPMrootDomain`、`MACH_RCV_LARGE_IDENTITY`、OOL 快照与 `MAP_MEM_USE_DATA_ADDR`）。**请勿 `git reset` 回退已有提交或用户修改**。

工作区当前有 15 个已修改文件与 4 个未跟踪路径，用途与保留策略如下：

| 文件 | 本轮改动内容 | 状态与后续处理 |
|---|---|---|
| [README.md](../README.md)、[docs/images/lock-screen.png](images/lock-screen.png) | 新增 Windows x64 运行 macOS 锁屏实拍图展示 | **用户改动，原样保留** |
| [src/vfs.rs](../src/vfs.rs) | `/private/etc/pam.d` 只读模板映射（原路径优先、27 节点、含单测） | **正式修复，保留** |
| [src/runtime.rs](../src/runtime.rs) | `kern.hostid`、`auditon(A_GETCOND/OLDGETCOND)`；另有临时 `sample_stacks`（L736）与 `audit-check` 打印（L1315） | **保留正式修复；P2 移除临时打印及 L289 `WSM_SAMPLE_IMAGES`** |
| [src/runtime/mach.rs](../src/runtime/mach.rs)、[src/ipc.rs](../src/ipc.rs)、[src/ipc/kernel.rs](../src/ipc/kernel.rs) | MIG `3218` 44B flavor `5`/`6`（`EnableDonation`）、`process_audit_token`、`CaptureNextFrame` | **正式修复，保留；接手在此处继续补齐 MIG `3215` 与进程终止 IPC** |
| [src/ipc/kernel/display.rs](../src/ipc/kernel/display.rs) | 会话内 `capture_next` 原子标志触发额外单帧 BMP 留存 | **正式功能，保留** |
| [src/ipc/kernel/queue.rs](../src/ipc/kernel/queue.rs)、[src/runtime/mach/iokit/methods.rs](../src/runtime/mach/iokit/methods.rs) | 已移除窗口消息、CA 事务字节转储与面板电源临时打印 | **`queue.rs` 仍余少量 `WSM_IPC_GRAPH` / `WSM_DUMP_CA_TXN` 分支，P2 一并清理** |
| [src/runtime/boot.rs](../src/runtime/boot.rs) | `GRAPHICS` 加入 `sessionlogoutd`、`coreservices.appleevents`；`GraphicsProbe` 增加 `GRAPHICS_AGENTS` 过滤 | **正式改动，保留** |
| [crates/wsm-display/src/lib.rs](../crates/wsm-display/src/lib.rs) | `initial_bounds` 按显示器工作区等比缩放初始窗口且 `SWP_NOACTIVATE` 不抢焦点，含 2 项单测 | **正式修复，保留** |
| [Cargo.toml](../Cargo.toml)、[tests/common/win_input.rs](../tests/common/win_input.rs) | 仅针对当前 `Session::id()` 的可见 `WSM.DXGI` 窗口用 `PostMessageW` 发送键鼠消息（不抢焦点、不动系统指针） | **测试基础设施，保留；P1 补充注销组合键辅助** |
| [tests/common/cursor.rs](../tests/common/cursor.rs) | 6 点轨迹测量 `WM_MOUSEMOVE` → 客体光标层呈现延迟，含单测 | **测试基础设施，保留** |
| [tests/common/gui_session.rs](../tests/common/gui_session.rs) | 45s 超时查询 `gui/501` 活跃 Aqua 作业、校验 `audit_token`（UID 501 + 非初始 ASID）及连续 5s `Stable` 判定，含 7 项单测 | **测试基础设施，保留（最后一次子代理合入 `Stable` 后尚未重跑编译）** |
| [tests/phase5_audit.rs](../tests/phase5_audit.rs)、[tests/phase5_identity.rs](../tests/phase5_identity.rs) | `kern.hostid` / `A_GETCOND` 单测；事件端口 flavor `5`/`6` 与 `process_audit_token` 单测 | **正式回归测试，保留（`check15.log` 已通过）** |
| [tests/phase5_graphics.rs](../tests/phase5_graphics.rs) | 集成光标延迟测量与自动口令输入，含临时 `WSM_LS_FIXTURE` 缓存加速分支（L222–L232） | **P1 补完 `Stable` + 注销闭环后，P2 必须删除 `WSM_LS_FIXTURE`** |

### 2. 本机运行环境与磁盘注意事项

- **进程状态**：当前无残留 `wsm.exe`、`wsm-sessiond.exe` 或 `cargo.exe` 进程。固件测试和同一 `target` 编译链接**严禁并行**。
- **磁盘空间告警**：`E:` 盘当前可用空间约 **3.64 GiB**。`target/phase5/` 下存有 `frame76`–`frame90`、`login1`–`login15` 日志及大量 1080p BMP 帧（单帧约 `8.3 MB`）。继续跑多轮图形测试前，请先清理早期冗余的 `*-frames/*.bmp`，**保留关键证据图**（如 `target/phase5/frame90-frames/login.png`、`target/phase5/login9-frames/controls.png`）。
- **本地只读缓存分析工具**：`target/phase5/` 下有前序整理的 `inspectcache.py`、`sy.py` 及符号表 `sky.sym`、`ca.sym`、`appkit.sym`、`lui.sym`（仅读 `runtime-out/cache/dyld_shared_cache_arm64e*`），调试时可直接复用，切勿加入版本库。

---

## 五、接手执行顺序（直至完成 Phase 5）

> **重要验收准则**：
> 1. **必须目视实际画面**，不得仅凭进程存活、`launchctl print` 或帧计数宣称桌面或登录界面可用。查看宿主 `WSM — macOS` 窗口或转换客体捕获帧时，不得抢夺用户其他窗口焦点或注入全局系统输入。
> 2. **严格保护凭证安全**：测试仅使用 `tests/common/directory.rs` 每轮随机生成的临时账户口令，严禁将口令明文、逐键扫描码或输入期连续截图输出到日志与文档。

### P0　补齐 MIG `3215` 与 syscall `520`，推进 Aqua 桌面渲染

1. 按第三节方案实现 **MIG `3215`（`mach_port_extract_right`）** 与 **BSD syscall `520`（`terminate_with_payload`）**，先跑无固件单测确认通过：
   ```powershell
   Remove-Item Env:WSM_REIMS_DLL -ErrorAction SilentlyContinue
   cargo test --locked --release -p wsm-display --lib
   cargo test --locked --release --lib
   cargo test --locked --release --test phase3_ipc --test phase4_spawn --test phase5_audit --test phase5_identity --test phase5_graphics
   ```
2. 运行一轮图形登录探测（开发定位阶段可暂设 `WSM_LS_FIXTURE=target/phase5/cache86` 节省约 220s LaunchServices 建库时间），验证 `loginwindow` 在切入 `gui/501` 后不再触发 `CAContextInternal.mm:4066` 崩溃，且 `launchd` 保持存活。
3. **目视检查登录后的实际画面**：
   - 若 `loginwindow` 正常收尾后已呈现真实 Aqua 桌面（壁纸、Dock、菜单栏或 Finder），进入 P1；
   - 若仍停留在黑底转圈过渡页，沿 `login15.log` 中崩溃前的现场继续排查：当时 `Dock`、`SystemUIServer`、`Finder` 主线程均停在 `svc=220`（`getattrlist`），而 `loginwindow` 在等待 `_desktopReadyIsRegistered` / `_SLSTransactionWaitSource`。优先核查 `getattrlist` 返回属性是否阻塞了核心桌面组件完成就绪注册（另留意 `MenuBarAgent` 沙盒容器退出 1 重启及 `launchd` 查询 memorystatus 警告是否构成阻塞）。

### P1　完成“登录 → 稳定 Aqua → 注销 → 返回可交互登录界面”端到端闭环

1. **补充客体注销触发**：在 [tests/common/win_input.rs](../tests/common/win_input.rs) 中为当前会话窗口补充组合键发送辅助（固件 AppKit 菜单确认不带确认弹窗的立即注销快捷键为 `⌥⇧⌘Q`，或配合标准注销确认流程），仅通过窗口消息投递至本会话 `WSM.DXGI`。
2. **完善 [tests/phase5_graphics.rs](../tests/phase5_graphics.rs) 验收状态机**：
   - 登录页广域内容稳定后，执行 `cursor::measure` 验证光标实时跟随，随后点击密码框并提交当轮随机口令；
   - 使用 [tests/common/gui_session.rs](../tests/common/gui_session.rs) 的 `gui_session::Stable` 确认同一 UID 501、真实登录 ASID 的 Aqua 作业连续存活满 5 秒，并留存/目视核验进入 Aqua 后的真实桌面画面；
   - 触发客体注销，等待原 Aqua 进程退出、`gui_session::probe` 返回精确 `State::Absent`（退出码 `112`）；
   - 处理注销期间 `WindowServer` 与新 `loginwindow` 实例重启后的 PID 更新（同时匹配 `WINDOW_SERVER` 与 `RESOLVED_SERVER`），确认新 `SecurityAgent` 重新呈现广域稳定的登录界面，并通过非敏感测试字符输入+退格及目视截图验证返回后的登录页可正常交互。
3. **无缓存冷启动验证**：删除 `WSM_LS_FIXTURE` 支持，留足 `WSM_OBSERVE_SECONDS`（冷启动建库 + 登录 + Aqua 驻留 + 注销重绘），完整跑通一次冷启动图形登录与注销闭环。

### P2　清理诊断代码、全量串行回归与文档更新

1. **清理所有临时诊断**：
   - 移除 `src/runtime.rs` 的 `exit` 栈采样、`audit-check` 打印与 `WSM_SAMPLE_IMAGES`；
   - 移除 `src/runtime/threads.rs` 的 `sample_stacks`；
   - 移除 `src/ipc/kernel/queue.rs` 的 `WSM_IPC_GRAPH` 与 `WSM_DUMP_CA_TXN`；
   - 确认 `tests/phase5_graphics.rs` 中 `WSM_LS_FIXTURE` 已移除。
2. **格式与差异检查**（针对改动文件执行 `rustfmt --edition 2024 --config skip_children=true` 与 `git diff --check`，避免无关历史代码大范围重排）。
3. **串行执行全套回归测试**（切勿并行启动多组固件）：
   ```powershell
   Remove-Item Env:WSM_REIMS_DLL -ErrorAction SilentlyContinue
   git diff --check
   cargo test --workspace --locked --release --all-targets --no-fail-fast
   cargo test --locked --release --no-fail-fast --test phase5_launchctl --test phase5_services -- --ignored --nocapture --test-threads=1
   cargo test --locked --release --test phase5_vault --test phase5_launchservices -- --include-ignored --nocapture --test-threads=1

   $env:WSM_REIMS_DLL = (Resolve-Path .\target\wsm-vgpu\release\wsm_reims.dll).Path
   cargo test --locked --release -p wsm-vgpu -p wsm-display -- --include-ignored --nocapture
   cargo test --locked --release --test phase5_iokit -- --include-ignored --nocapture --test-threads=1
   ```
   随后在可交互 Windows 桌面运行包含光标延迟测量、登录与注销闭环的 `phase5_graphics` 正式验收。
4. **同步更新项目文档**：全部实测通过并留存日志与目视证据后，更新 [docs/07-roadmap.md](07-roadmap.md)、[docs/reims-vgpu.md](reims-vgpu.md)、[docs/phase5-services.md](phase5-services.md) 与 [README.md](../README.md) 的阶段完成状态。
