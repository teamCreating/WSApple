# Phase 0 · Windows x64 双端执行基线

**结论**　iNT 与 WSM 的共享测试 8/8 通过。WSM 三后端示例通过，执行和虚拟内存专项 15/16 通过。唯一失败是 Dynarmic 执行 `XPACI` 时报告未定义指令。保留该失败作为后续融合的对照，Dynarmic 尚未通过完整指令验证。

[实测记录](windows-x64.json) 保存了宿主与脚本的 SHA-256、测试输入、逐项输出、退出码和测试名。新测量保存在 `.cache/phase0/<时间戳>/`，不会覆盖这份记录。

## 比较什么

```mermaid
flowchart LR
    P["同一份 ARM64 Mach-O<br/>及只改 CPU 标记的副本"]
    P --> I["iNT 直启"]
    P --> L["wsapple.ps1"]
    P --> W["WSM 直启"]
    L -->|ios| I
    L -->|macos| W
    I --> R["逐项核对输出、错误和退出码"]
    W --> R
    R --> J["report.json"]
    D["WSM 三后端示例"] --> J
    T["执行 7 项 · VM 8 项 · XPACI 单测"] --> J
```

[样本生成器](../../integration/darwin.py) 直接生成 `__TEXT` 和 `LC_MAIN`，无需固件、SDK 或 dyld。调用 `task_self_trap` 前清零 `x0`，拒绝空端口和失效端口。只有写满 13 字节才以 37 退出，任一检查失败返回 99。直启和根启动器分别运行两种输入，共 8 次。

| 输入 | iNT 两条路径 | WSM 两条路径 |
| --- | --- | --- |
| ARM64 | 标准输出 `Darwin ARM64\n`，无标准错误，退出 37 | 同左 |
| 仅将 CPU 类型改为 `0x01000007` | 无标准输出，报告 `expected a thin ARM64 MH_EXECUTE`，退出 125 | 无标准输出，报告 `expected ARM64 Mach-O, got CPU type 0x1000007`，退出 1 |

补充反向验证时，将样本的第一次 `svc` 分别替换为空操作和 `mov w0, #-1`。两个宿主直启均无输出并返回 99，共 4 次。两个变体只用于检查样本自身，未计入 8 次共享测试。

## 复测

在 Windows x64 的 PowerShell 7 开发者终端，进入 WSApple 根目录。已构建过两个宿主时可以直接执行 `./test.ps1 -Suite Shared` 和 `./test.ps1 -Suite Phase0`。要严格复现历史版本，使用独立的干净工作树，避免当前实验代码或旧二进制混入结果。

```powershell
$base = Join-Path (Split-Path -Parent $PWD.Path) 'WSApple-baseline'
git worktree add --detach $base 7b3585bb648b27b44776b776b94023fa150f5ef7
pwsh -NoProfile -File "$base/build.ps1" -Target iNT -Arm64 -Test
pwsh -NoProfile -File "$base/build.ps1" -Target WSM
```

以上准备只做一次。再次测量时将 `$base` 指向已构建的目录。在当前仓库运行以下命令，测试脚本取自当前版本，两个宿主、根启动器和 Rust 测试取自 `$base`。

```powershell
& "$base/iNT/.venv/Scripts/python.exe" -B integration/test_phase0.py -v
pwsh -NoProfile -File ./test.ps1 -Suite Shared -RuntimeRoot $base
pwsh -NoProfile -File ./test.ps1 -Suite Phase0 -RuntimeRoot $base
$LASTEXITCODE
```

使用 [根目录构建说明](../../readme.md) 列出的工具。若 Rust 未加入 PATH，WSM 构建可指定 `-RustBin` 和 `-CargoHome`，并让复测使用相同的 PATH 与 `CARGO_HOME`。[记录器](../../integration/phase0.py) 优先搜索运行目录和脚本仓库中的工具缓存。变更源码或切换版本后先重建，比较时同时核对 `runtime_commit`、`runtime_dirty` 和二进制指纹。

| Phase0 退出码 | 含义 |
| --- | --- |
| 0 | 共享测试、示例和全部专项均通过，包括 XPACI |
| 1 | 新失败、缺项或无法完成。查看当次的 `report.json` 和对应日志 |
| 2 | 只有经核对的 XPACI 已知失败。仍为非零，不应在 CI 中当作通过 |

## 可复现的故障

[execution.rs](../../wsm/tests/execution.rs) 的 7 项对照解释器和基线 JIT。[vm_and_dynarmic.rs](../../wsm/tests/vm_and_dynarmic.rs) 的 9 项分两次执行。先运行其余 8 项，再精确筛选 `dynarmic_lse_atomics_ldapr_pauth_fjcvtzs_tls_and_cntvct`。单测在第 212 行断言失败，Cargo 退出 101。

```text
PC 0x100040008    0xDAC143EA    XPACI X10
 left: UndefinedInsn { pc: 4295229448, code: 0 }
right: Svc(128)
```

只有用例文件的 Git 对象、失败用例、退出码、PC、异常码和期望值均匹配，才归入 `known_failure`。若同时出现其他失败，整体返回 1。修复后应让原断言通过，并复跑完整矩阵。

## 版本和验证边界

| 项目 | 实测范围 |
| --- | --- |
| 源码 | WSApple `7b3585b`，包含 iNT `3ac86eb` 与 WSM `429c994` 的历史。单独保留的 `core/abi`、`core/macho`、`core/ipc`、根 Cargo 工作区和配套改动未纳入基线 |
| 环境 | Windows 10 22H2 x64，构建号 19045。PowerShell 7.7.0、Python 3.13.5、Zig 0.14.1、Rust/Cargo 1.90.0、MSVC 14.51.36231 |
| 执行 | iNT 使用 [Unicorn 2.1.4](../../iNT/tools/build-unicorn.ps1) `8028ec43`。WSM 示例对照解释器、基线 JIT 与 [锁定的 Dynarmic](../../tools/wsm/sources.lock) `fa4b9619`。WSM 的 `run` 路径使用 Dynarmic |
| Windows ARM64 | `iuwp-arm64.exe` 和 `iuwp-native-arm64.exe` 均交叉链接为 ARM64 PE。x64 主机未执行这两个文件，未验证 Windows ARM64 真机或 WSM ARM64 宿主 |
| 产品目标 | 本阶段验证无固件执行。完整 macOS/iOS 用户态、按需系统服务和同一应用实例在 Windows 窗口与系统桌面间切换，均需后续独立验收 |

### 额外 iNT 回归

`-Target iNT -Arm64 -Test` 返回 0。网络组的 8 项依赖 `--sysroot`，本次未提供固件。Win32 剪贴板测试创建窗口站失败，系统错误 183，按测试逻辑跳过。以上项目未计入 Phase 0 的共享或 Rust 专项结果。

单独构建 iNT 时，缓存与系统启动组 51 项通过，4 项因缺少 x64 IPC 桥而跳过。沿用该版本的桥接构建脚本和固定输入，桥接单测选中 9 项，均通过，另 3 项未选取。补测命令如下。

```powershell
pwsh -NoProfile -File "$base/iNT/tools/wsm/phase3/build.ps1" -RuntimeOnly -OutputDirectory "$base/iNT/build"
Push-Location "$base/iNT"
try {
    & ./.venv/Scripts/python.exe -B tests/cache.py
    & ./.venv/Scripts/python.exe -B tests/cache.py -k test_boot_spawns_critical_child
} finally {
    Pop-Location
}
```

**扩展回归仍有失败。** 补桥后缓存与启动组 54/55 通过，原先跳过的 4 项均通过。[关键子进程测试](../../iNT/tests/cache.py#L428) 在 `policy=2, mode=abort` 时触发 `guest exceeded execution budget`，期望退出 0，实际为 125。按原来的 6 秒客体预算单独重跑时，`abort` 和 `policy=1, mode=nonzero` 都出现预算超限。首次无桥回归中此用例通过。保留原测试和时间限制，此结果单独跟踪，不计入 `XPACI` 的已知失败。

再次对照时，仅将 SHA-256 相同的 `iuwp.exe` 复制到空临时目录，将测试模块的 `HOST` 指向该副本，在该目录清除继承的 `IUWP_`、`WSM_`、`DYLD_` 变量后重跑同一用例。无桥对照通过，耗时 59.36 秒。目录、环境与运行时负载也可能影响时序，尚不能据此认定 IPC 桥是根因。
