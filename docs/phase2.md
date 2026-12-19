# Phase 2 双宿主装载与执行

以 WSApple 集成提交 `7b3585b` 为对照。目标是让 iNT 和 WSM 运行同一份无固件 ARM64 映像，按平台选择双架构映像中的代码，并分别使用对应系统的原版 dyld。

## 复测

在 Windows x64 的 PowerShell 7 中，从仓库根目录运行。安装 Rust MSVC 工具链、Visual Studio C++ 与 CMake、uv 后，按以下顺序构建。iNT 的测试构建还会准备 TapLamp、UIKit 桥及 Pillow。

```powershell
./build.ps1 -Target iNT -Test
./test.ps1 -Suite Phase2Offline
./test.ps1 -Suite Phase2 -Sysroot D:/ios/sysroot -MacRuntime D:/mac/runtime-out
```

离线套件会构建 WSM 并执行共用库、指令、VM、装载器和两端 CLI 回归。完整套件还需要 [iNT 系统根](../iNT/docs/TESTING.md) 和 [WSM 预处理目录](../wsm/README.md)，缺少任一资产时会报错。也可以用 `WSM_RUNTIME_DIR` 提供 macOS 目录。测试使用临时可写目录，保留原有应用库及 Data 卷。

仅验证命令行时，可从官方 IPSW 提取较小的运行目录。以下示例在工作区根目录执行，输出目录需为空。它保留完整的 `/bin`、dyld、共享缓存及必要的目录和配置，并在清单中标记 `phase2_cli`。启动系统会话时请使用默认的完整安装。

```powershell
./wsm/target/release/wsm-fwprep.exe install --phase2-cli --ipsw D:/mac/UniversalMac_27.3_26C62_Restore.ipsw --board j313ap --out D:/mac/cli
./wsm/target/release/wsm-fwprep.exe verify --dir D:/mac/cli
```

## 调用路径

| 边界 | iOS | macOS |
| --- | --- | --- |
| 通用映像 | [readImage](../iNT/src/loader/link.hpp) 经 ioswine 兼容入口调用 [select_slice](../core/macho/slice.hpp)，优先 arm64 | [parse_macho64](../wsm/src/loader.rs) 经 [Rust 包装](../core/macho/src/lib.rs) 和 [C ABI v1](../core/macho/src/ffi.cpp) 调用相同函数，优先 arm64e |
| 装载命令 | [parse](../iNT/src/loader/image.hpp) 通过访问器读取 iOS 的导入、初始化器和链式修正信息 | Rust 取得已校验的段和入口，再按 VM 布局计算 slide |
| 页与缓存 | [SharedCache](../iNT/src/loader/cache.hpp) 按需读取和重定位缓存页 | [map_shared_cache](../wsm/src/loader.rs) 预检所有文件、地址与权限，再映射预处理的 slide-0 文件 |
| 执行 | [Unicorn](../engines/ios/unicorn.cpp) 或[有限的 ARM64 原生路径](../engines/ios/native.cpp) | [Dynarmic](../engines/dynarmic/mod.rs)，保留[解释器和基线 JIT](../engines/reference/mod.rs)作对照 |

[C++ 命令解析器](../core/macho/load.hpp) 负责头、段、入口、UUID 和动态链接器信息。缓存中的库只提供装载命令，其段数据由缓存映射提供。读取普通文件时，文件偏移与长度必须落在所选切片内。Rust 先取段数，再以自有缓冲区接收定长记录。

[arm64.def](../core/abi/arm64.def) 定义 16 KiB 页、commpage 字段、24 MHz 时钟和 125/3 的纳秒换算比例。[Darwin 接口](../core/abi/darwin.hpp) 校验页范围、保护位和子缓存名，也根据 `svc #0x80` 的 W16 区分 BSD、Mach、时钟和机器相关调用。寄存器、CPU 实例、页表和 Windows 句柄由各进程持有。平台保留各自的地址上限、系统库、权限策略、TLS 处理和调度器。

## 如何判断结果

- [双宿主探针](../integration/phase2.py) 打印每个输入的 SHA-256 和两端的输出。FAT32 与 FAT64 的条目顺序相反。iNT 输出 arm64，WSM 输出 arm64e，退出码均为 37。损坏的架构表或越过文件末尾的段必须在产生客体输出前被拒绝。
- [跨页探针](../integration/phase2.s) 在两个相邻页的交界写入时间基准。将第二页改为只读后，再次写入必须失败并保持两个值不变。解除映射后在同址重新分配，检查新页为零且可以写入。成功返回 51，检查失败返回 99。
- [指令测试](../wsm/tests/vm_and_dynarmic.rs) 保留 Phase 0 的 XPACI 断言。WSM 在取指时复用固件工具的指令转换逻辑，保留数据读取时的原始字节。此模式模拟 arm64e 的普通指针执行语义，PACGA 标签不等同于 Apple 硬件认证结果。
- [macOS 固件测试](../wsm/tests/phase2_firmware.rs) 检查三个真实 CLI 均退出 0，逐字核对 echo 和 pwd，并比较 ls 与固件中完整的非隐藏 /bin 条目。每项限时 30 秒。
- [iOS 固件测试](../iNT/tests/firmware.py) 核对原始 TapLamp 包、安装文件、控制台日志、320×480 图像颜色、标题轮廓与点击前后的变化。证据输出到 `iNT/build/taplamp-off.png` 和 `iNT/build/taplamp-on.png`。

## Windows x64 实测

2026-12-20（UTC+08:00）在 Windows 10 22H2 构建 19045 上复测，基于包含 [Phase 0](phase0/README.md) 的 `feb9fc2`，使用 PowerShell 7.7、Rust 1.90、Zig 0.14.1。离线套件的共用库 15 项、WSM 专项 44 项、共享路径 8 项、双宿主 10 次调用均通过。

完整套件运行时的宿主 SHA-256 如下。

```text
iNT/build/iuwp.exe          ae4a3f2065825792ba6259ea2fc3f65e795852c4d9d991a04204a7a864f73a1d
wsm/target/release/wsm.exe  1b20b35d52a1dad85113d1a460641602285f221321700f51ff7b2896072582d5
```

| 同一输入 | iNT 的标准输出及退出码 | WSM 的标准输出及退出码 |
| --- | --- | --- |
| FAT32，arm64 在前 | `CPU:   arm64\n`，37 | `CPU:  arm64e\n`，37 |
| FAT64，arm64e 在前 | `CPU:   arm64\n`，37 | `CPU:  arm64e\n`，37 |
| 架构表末项的偏移溢出 | 空，125 | 空，1 |
| 段超出文件 1 字节 | 空，125 | 空，1 |
| 跨页写、改权、换页 | 空，51 | 空，51 |

两个损坏样本由脚本就地生成。架构表错误分别报告 `truncated Mach-O or invalid universal binary` 和 `invalid Mach-O architecture table`，段错误均报告 `invalid segment range or protection`。五个输入的 SHA-256 如下。

```text
fat32        1877d50488d758d99c3db3fdea3b3e5e74fafc429749686f2e6512028c869833
fat64        f1808031fd6b3f7337e1cf3dde931469cf7e4f6ffeb03118342419d5eb0d9a23
bad-table    c02c3895b204157358befe72476271200d4897030ff6a1213557be4a88375f2e
bad-segment  94a8a40ce087d72d59f3b1d12714ebae0f9adf45b8562935e7b84134b42a1551
vm           2cbfe8a8a9295ab23b5203d3b9d8c73dc99d92ba18d07b4228fce7a8d980c8b0
```

### macOS

官方 UniversalMac 27.3（26C62，j313ap）IPSW 的 SHA-256 为 `4a7db30fe135832b8955753c21722894324640f6cf772a5cb7522cda31d9cb87`。命令行安装通过 `verify` 校验，含 228 个文件系统条目、82 个缓存文件、355 个设备树节点和 18,577 个信任缓存条目。缓存 UUID 为 `E5C038AD-820A-3CD0-B4AC-962803B1EDB0`，磁盘指令补丁数为 0。

三个程序都指定 `/usr/lib/dyld`。装载器选取的 CPU 子类型均为 `0x80000002`。dyld 自身的切片位于 `0x120000`，echo 和 pwd 位于 `0xc000`，ls 位于 `0x10000`。

| 调用 | 标准输出 | 退出码 |
| --- | --- | --- |
| `/bin/echo hello` | `hello\n` | 0 |
| 工作目录为 `/System/Library` 时运行 `/bin/pwd -P` | `/System/Library\n` | 0 |
| `/bin/ls /bin` | 37 个非隐藏条目，与宿主读取同一固件的结果逐项一致 | 0 |

以下为 ls 的输出，实际每个名称占一行。

```text
[ bash cat chmod cp csh dash date dd df echo ed expr hostname kill ksh
launchctl link ln ls mkdir mv pax ps pwd realpath rm rmdir sh sleep stty
sync tcsh test unlink wait4path zsh
```

第一次运行 echo 时在 `0x180409890` 触发断点。WSM 的数据访存已支持 Top Byte Ignore，最初的 XPACD 转换却清除了软件存放在顶字节的标记。修正后，XPACD 保留该字节，XPACI 仍按原断言清除高 16 位。两种行为都有寄存器级测试，固件程序和测试的退出条件保持原样。

### iOS

iPhone14,7 的 iOS 27.3（24C69）系统根运行原始 TapLamp，安装前后 IPA 字节相同。两次启动均退出 0，标准错误为空。第一次输出 `TapLamp: scene connected (OFF)`，蓝底白字显示「Lamp OFF - tap to turn on」。第二次在中心点击后追加 `TapLamp: touchUpInside -> ON`，画面切换为黄底黑字「Lamp ON - tap to turn off」。

本次 TapLamp 文件的 SHA-256 记录如下。截图位于本地构建目录。

```text
TapLamp.ipa       36bf44529c7fd22c23ff9ce7a5735163c6409bb09251e036837ec136af881f4b
taplamp-off.png   47a2c2c296648c4eb0b5a42372760f2f474a9dbec774f52b63ded460bcc96b52
taplamp-on.png    e287c7764e0ee829800f535e8178148e950a64206bfd8ec13e83afe665f3ed96
```

### 额外复测

- Phase 0 的三后端示例和原 XPACI 断言通过。带同版本 x64 IPC 桥的 iNT 缓存与启动测试通过 55/55。关键子进程单独运行及整组运行时均使用原来的 6 秒客体预算。本次未复现历史超时，无法据此判断当时的根因。
- iNT Quick 通过。提供系统根后，网络测试通过 23/23。Win32 剪贴板测试因创建窗口站失败（183）跳过，内存适配器测试通过。
- Windows ARM64 的 Unicorn 和原生宿主均交叉链接成功，PE 机器类型为 `0xaa64`。本机只执行了 Windows x64 宿主。
