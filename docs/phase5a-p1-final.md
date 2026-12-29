# Phase 5A · P1 最终复查

本轮在 Xeon E3-1275 v5、Windows x64、Zig 0.14.1、C++20、-O2 下复测。固件为 24C69。未运行整机冷启动，也没有据此估算 Setup、ExtensionKit、LaunchServices 或原生设备的耗时。

## 如何读结果

[逐批数据](phase5a-p1-final.csv) 覆盖 36 种计量项。除带 _us 后缀的墙钟微秒外，total 是 QueryThreadCycleTime 记录的整批线程周期。每对以 1 − B/A 算降幅后取中位数。偶数对先 A，奇数对先 B。首次共享发布 pair=-1 单列，不纳入配对。固件和 SVC 各在单个二进制内交替切换原路径与优化路径。内存及系统调用则运行两个不同版本的二进制。各组有重叠成本，百分比不可相加。

|方向和实际工作|每组配对数|配对周期降幅中位数|判断|
|---|---:|---:|---|
|P1-1 · 私有建树对照共享接入及首次查询|16|70.19%|16 对更快，墙钟降低 70.35%|
|P1-1 · 1 万次命中和 1 万次缺失|16|33.09%|15 对更快，AB 和 BA 分别为 18.28% 和 37.01%，仅代表这两个查询键|
|P1-2 · 五种带参数的 SVC 回调|24|21.60%–26.17%|保留 PC、指令验证及固定预算，两个无参数时钟陷阱未认定收益|
|P1-2 · 四种 SVC 返回回调|24|21.24%–23.50%|单值、错误、双值和混合均改善，不含 Darwin 服务体|
|P1-3 · 普通 madvise 1、9、2204 页|24|77.79%、91.65%、99.94%|仅连续范围且不清零的提示，三组均 24 对更快|
|P1-3 · 重复 Mach 保护 9、225 页|24|69.38%、85.93%|均 24 对更快，单页方向受测试顺序影响|
|P1-3 · 重复 BSD mprotect 1、9、225 页|24|22.82%、72.86%、86.48%|实际切换权限时仍需后端操作，不认定切换稳定加速|
|P1-4 · 同页、跨页、双输出 gettimeofday|24|59.33%、29.89%、33.39%|包含单页拷贝与按需采样的累积影响，三组均 24 对更快|
|P1-4 · getrlimit、sigprocmask|24|57.30%、58.55%|均 24 对更快，仍检查实时权限|

## 代码复查与剩余成本

- **P1-1** 修复了无窗口 init 接入点早于子进程表创建的问题。早期子进程没有共享句柄时仍走私有路径。首次发布及查询为 4666 微秒，后续共享接入中位数 1540.5 微秒。主文件与 86 个子缓存的布局读取中位数仍为 9219.5 微秒，仅 9/16 对更快。未扩大 exec 复用范围，原有同进程复用只按主文件身份、大小、时间核对，不保证检测独立子缓存的原位修改。后续优先分离打开与布局解析，补子缓存失效测试，再考虑减少重复工作。普通 VFS 仍有 [路径重放](phase5a-p1-firmware.md) 揭示的目录与属性开销。
- **P1-2** 读取仍在确认 SVC 后执行。返回时只更新当前 CPU 的 X0、CF 和存在的 X1。每批 4096 次 SVC，预算 0x20004000。另跑 unicorn_indirect --bench，预热后各 7 批、每批 200 万次间接分支。无冲突和刻意构造的跳转槽冲突分别为 37.457 和 193.281 周期/分支的中位数。仅作压力测试，下一步须确认真实负载的冲突占比。16 KiB 页 TLB 夹具在 128 次遍历 1024 页时回填 1024 次。未改执行预算、公平性及跨进程翻译块隔离。
- **P1-3** 检查了占用区间拆分、冷页和驻留页混合、权限上限、错误码优先级和后端更新顺序。当前数字来自 WindowsMemory，不能据此估算 Unicorn 的 TLB 刷新、写时复制或硬缺页开销。
- **P1-4** 单页缓存只存页表节点，解除映射前失效。跨两页缓存实验因单页回退已撤回。仍按原序采样并写回所请求的时钟。未改 IPC 核心。
- **P1-5** 统一复测现有可配对夹具。仍缺少独立 ARM 算术和首次翻译、Mach IPC 往返与唤醒、固件映射共享率、系统空闲资源及应用交互和帧时间的统一对照。固定工作量测试不能替代这些负载。

## 复测方法与验收边界

从仓库根目录执行。需要 build/hello 和测试程序旁的 iuwp_phase3.dll。此次原生后端 A 使用 823c9b9 头文件，B 使用 7ce5afb 头文件，两者都编译 ad68c12 的 iNT/tests/native_memory.cpp。使用该版夹具是为了让不含 FirmwareIndex 接口的 A 也能编译。完整新版 native_memory 另行回归。后续若比较两个都含新接口的版本，可在两边使用同一最新夹具。两版的编译选项为 `zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -Wall -Wextra -I<版本>/iNT/src -I<版本>/iNT/third_party/idroid <夹具> -lbcrypt -lws2_32 -liphlpapi -lcrypt32 -o <程序>`。

其余三个程序分别用当前分支的 firmware_index.cpp、unicorn_svc.c、unicorn_svc_result.c 编译，与 iNT/build.ps1 的 x64 Test 模式一致。固件 A 使用私有解析，B 使用共享表。SVC 的 A 使用通用寄存器接口，B 使用 x64 专用接口。按本机目录复测如下，输出文件需为新路径。

```powershell
python -B iNT/tests/p1_bench.py --reference build/ret/auditBase.exe --candidate build/ret/auditFinal.exe --index build/ret/firmware_index.exe --sysroot ../iUWP/build/full5a-bundles-24C69 --svc build/ret/svc.exe --result build/ret/svc_result.exe --output build/ret/p1-rerun.csv
```

[复测脚本](../iNT/tests/p1_bench.py) 校验组别、顺序、调用数和预算。独立复算确认 824 对数据以及首次发布的 5 条单列记录。无效样本检查覆盖缺失、重复、反序、工作量不同、预算不同及零计时。另有 [间接跳转测量](phase5a-p1-indirect.csv)，该夹具为两个不同工作负载，未计入配对降幅。

通过模块依赖、loader_cache、firmware_index、native_memory、7 项 Unicorn 夹具及全部 4822 个真实镜像名核对。ed7c3c6 将应用子进程的固件句柄检查和系统子进程接收逻辑与 P0 的唤醒句柄分开。Git 预检与 P0 493d9d4 无冲突。P1 及临时合并快照的 x64 宿主分别通过 24C69 --check-system 和 10 项客体启动、换像及身份测试。快照使用 P0 本地已构建的 IPC 组件。未实际合并分支，未测试整机并发、真实 Setup 交互及 300 秒目标。

相关记录见 [固件](phase5a-p1-firmware.md)、[引擎](phase5a-p1-engine.md)、[内存](phase5a-p1-memory.md)、[短调用](phase5a-p1-copies.md) 和 [中期复查](phase5a-p1-review.md)。
