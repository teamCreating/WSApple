# P1-1 只读固件索引

基线为 main 823c9b9，独立工作树 iUWP-p1。P0 负责调度、Mach IPC 和并行启动链。P1-1 限于宿主只读文件、加载器、传递可选只读索引所需的宿主启动记录和测试。整机测量先检查其他工作树正在运行的宿主，独占本机，用独立新卷。

## 第 209 轮路径重放

本机 Xeon E3-1275 v5，D27AP 24C69。使用 Zig 的 x86_64-windows-gnu C++20，-O2。以下命令从项目根运行，传入同轮已经停止的卷。TSV 每列依次为卷、操作、原始路径、线程周期、墙钟纳秒、结果指纹。原始结果只保留在本地 build/base.tsv。

```powershell
& $zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -Wall -Wextra -IiNT/src -IiNT/third_party/idroid iNT/tests/firmware_replay.cpp -lbcrypt -lws2_32 -liphlpapi -lcrypt32 -o build/base.exe
python -B iNT/tests/firmware_replay.py ../iUWP-perf/build/phase5a-all-209 ../iUWP/build/full5a-bundles-24C69 ../iUWP-perf/build/phase5a-var-209 build/base.exe build/base.tsv
```

|卷|操作|次数|路径数|重复 %|十亿线程周期|累计 ms|
|---|---|---:|---:|---:|---:|---:|
|固件|属性列表|71053|3134|95.59|29.67|8547|
|固件|open|28978|9368|67.67|22.41|6378|
|固件|open_nocancel|22819|4618|79.76|13.41|3831|
|固件|stat64|16241|3496|78.47|11.67|3348|
|固件|lstat64|13783|10599|23.10|8.44|2415|
|固件|access|7981|2888|63.81|4.27|1228|
|dyld|主缓存与 86 个子缓存布局|727|1|99.86|25.30|7123|
|dyld|首次索引及查询|727|1|99.86|13.51|3801|
|dyld|stat64|20083|1274|93.66|0.22|87|
|数据|lstat64|38339|6958|81.85|35.69|10338|
|数据|open|17128|5806|66.10|16.94|4883|

按日志内原顺序取可识别的绝对路径，保留只读打开的目录位、属性请求的执行位需求，包含失败。每份日志重建 Files 和 SharedCache，强制一次首次查找。重放只计 Files 打开、可选 stat、关闭和单列的加载器工作。目录枚举、实际读取内容、相对目录描述符、实时数据变化、客体拷入、时区虚拟链接与安全策略不在该测量范围。卷按路径别名和 dyld 名称近似归类。每条有计时开销，不能把累计值换算成启动节省。

单路径成本最高的是同一组 dyld 文件。主缓存 802816 字节，4822 项。优先消除跨宿主重复的名称树构建。布局仍须逐个打开文件、核验 UUID 和映射边界。固件属性中 /System 为 13024 次、4.13 十亿周期，/System/Library/ExtensionKit/Extensions 为 4080 次、2.58 十亿周期。需保留当前对象的权限和重解析检查。数据卷不进入索引。
