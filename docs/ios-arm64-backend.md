# Should iNT adopt a dedicated AArch64 to x64 recompiler?

**Keep the current x64 iOS engine as the default. Test hot code and ARM64e exits before committing to a replacement.** The existing Dynarmic probe executes some tight vector loops much faster than the patched Unicorn engine. It loses on both end-to-end application tests. Extending the probe's page table makes ordinary stack loads competitive but leaves most of the gap intact.

The practical decision for WSApple is where to spend the next engineering effort. For games and software compositing, start with the instructions and branches that dominate repeated frames. For UIKit startup, reduce whole-CPU handoffs on authenticated calls and measure first-visit compilation separately. A new universal backend would put both risks on the critical path at once.

## What we already have

- [iNT on Windows x64](../engines/ios/unicorn.cpp) uses [Unicorn 2.1.4](https://raw.githubusercontent.com/unicorn-engine/unicorn/8028ec436f2d9376525352dd38ed9ed6b9f6be10/README.md) with a [local patch series](../iNT/tools/build-unicorn.ps1). Its QEMU-derived translator already generates host machine code and links blocks. The patches specialize A64 dispatch, budget checks, memory, authentication, system calls and NEON. [QEMU's translator design](https://www.qemu.org/docs/master/devel/tcg.html) explains why linking, state recovery and invalidation have to work together.
- [WSM](../engines/dynarmic/mod.rs) uses Dynarmic for macOS on x64. The [experimental iOS host](../iNT/tools/wsm/README.md) already connects it to iNT's loader and Darwin process model. It has its own [tick accounting](../iNT/tools/wsm/ticks.ps1), [bridge](../iNT/tools/wsm/bridge.rs) and 512 MiB code reservation. WSM's ordinary configuration selects 64 MiB. The two hosts have different VM and event paths. Results compare complete integrations.
- In this study, ARM64 is the guest ISA. [Native execution on Windows ARM64](../iNT/src/execution/dispatch.hpp) addresses a separate machine and eligibility policy. All results below are for Windows x64.

## Application results

The primary series used all six orders of three hosts on one logical CPU. Each value is the median of six separate launches on the same 24C69 application sysroot. A is patched Unicorn. B is the pinned Dynarmic probe. C uses the same probe executable with a larger direct page table. All Foundation runs produced the expected UTF-8 output. All TapLamp runs reported both the scene connection and button callback and produced the same final 360 × 780 RGB image.

| Workload | A, Unicorn | B, Dynarmic 35-bit | C, Dynarmic 37-bit | C time / A time |
|---|---:|---:|---:|---:|
| Foundation | 292 ms | 1,031 ms | 963 ms | 3.29× |
| TapLamp | 4.758 s | 11.212 s | 10.152 s | 2.13× |

A finished first in all six triplets for both workloads. C beat B in four of six triplets in each workload. The ratio of medians suggests **9.45% less time** for TapLamp and **6.62% less time** for Foundation after widening. Those gains varied with run order and machine load. Even the fastest C run of TapLamp (8.89 s) took longer than the slowest A run (5.54 s).

Foundation measures a process launch through a string conversion and exit. TapLamp measures the offline launcher command through startup, a scripted tap, frame capture and exit. Installation, image decoding and hash comparison are outside the timer. Neither metric isolates touch latency or first frame. The [older Aidoku comparison](../iNT/tools/wsm/README.md) also favored Unicorn, but used different code, one run per host and concurrent work. It is excluded from these medians.

## Why the tight loops tell a different story

The [guest](../iNT/tools/wsm/kernels.c) executes the same A64 instructions on both hosts. Each column gives the median milliseconds of 12 launches in six ABBA blocks. Lower is better. The last column counts pairs in which B finished sooner.

| Work | A, Unicorn | B, Dynarmic | B wins |
|---|---:|---:|---:|
| 4,096 ADD and direct branch pairs, first visit | 4.140 | 17.334 | 0/12 |
| Same code, second visit | 0.104 | 0.190 | 1/12 |
| Integer sum with countdown | 3.121 | 2.107 | 11/12 |
| Sum through a fixed BLR and RET | 13.450 | 7.473 | 12/12 |
| Load from a writable global | 3.973 | 3.324 | 10/12 |
| Load from a read-only constant | 3.862 | 45.333 | 0/12 |
| Load from the main stack | 3.907 | 45.245 | 0/12 |
| UXTL and UMLAL | 7.583 | 4.018 | 12/12 |
| FMLA.4S, IXC clear | 128.382 | 5.684 | 12/12 |
| FMLA.4S, IXC set | 15.326 | 5.635 | 12/12 |
| Darwin getpid | 10.928 | 15.001 | 0/12 |

The two traversals include execution and dispatch. Their difference is a proxy for cold cost. A stream of tiny blocks stresses the compiler much more than a long straight-line function. All other rows use one discarded warm pass, then two million iterations per loop or 100,000 calls for getpid. BLR has one target. The three loads use the same function and repeatedly read the value seven. These are deliberately narrow tests.

One useful vector comparison is **2.72×** for FMLA with the sticky inexact flag already set. The larger **22.59×** ratio uses exactly representable increments that leave IXC clear for the entire run. The [current Unicorn helper](../iNT/tools/unicorn/neon-vector.patch) requires sticky inexact and several other conditions to use hardware FMA. Neither ratio estimates a typical game. A general solution must preserve rounding, exceptional values, FPCR and FPSR. [Dynarmic’s own optimization flags](https://raw.githubusercontent.com/x86sim/dynarmic/fa4b961903e5fbaea7e2dd21b43779b7cc9e7f12/src/dynarmic/interface/optimization_flags.h) distinguish safe block linking, return prediction and IR optimization from modes that sacrifice accuracy.

## What limits the probe

### The main iOS stack misses the inline page table

[iNT places the main stack](../iNT/src/darwin/process.hpp) just below [96 GiB](../iNT/third_party/idroid/kernel/vm.h). The [shared VM](../core/ipc/src/vm.rs) indexes 35 bits, covering only the first 32 GiB. The [wrapper](../wsm/crates/wsm-dynarmic-sys/cpp/wsm_dynarmic.cpp) disables mirroring. The pinned [Dynarmic configuration](https://raw.githubusercontent.com/x86sim/dynarmic/fa4b961903e5fbaea7e2dd21b43779b7cc9e7f12/src/dynarmic/interface/A64/config.h) and [x64 emitter](https://raw.githubusercontent.com/x86sim/dynarmic/fa4b961903e5fbaea7e2dd21b43779b7cc9e7f12/src/dynarmic/backend/x64/emit_x64_memory.h) take the checked callback on an out-of-range address or a null entry. The local build adapts the page shift to 14.

In an isolated copy, changing only `PAGE_TABLE_ADDR_BITS` from 35 to 37 covered the stack without moving it. In a separate B/C series of 12 pairs, stack loads fell from **44.048 to 3.452 ms** (12/12 faster). Read-only loads stayed at 45.632 and 45.045 ms. The VM's `fast_rw_ptr` deliberately excludes non-writable, copy-on-write, lazy and file-backed pages until eligible. Widening cannot change that.

The flat table costs `2^(bits − 14) × 8` bytes. Its [Windows commitment](https://learn.microsoft.com/en-us/windows/win32/api/memoryapi/nf-memoryapi-virtualalloc) rises from 16 to 64 MiB per execution VM. Physical residency depends on pages touched. A hypothetical 50 such VMs would add 2.34 GiB of commit. For production, test an iOS-specific second range or a small high-address translation cache before increasing the shared default. Keep writes, atomics and reads separate. Preserve COW, permission changes, alias invalidation, tagged pointers, cross-page faults and dynamic commpage clock reads.

### The largest group of returns to the host involves ARM64e

Separate diagnostic builds counted calls in the generated Rust CPU adapter and the iOS bridge. Each cell comes from one successful launch. The [raw counts](ios-arm64-callbacks.csv) include a second, smaller workload. Timing runs had no added counters.

| TapLamp event | 35-bit | 37-bit |
|---|---:|---:|
| Calls to probe_resume | 14,551,690 | 14,131,212 |
| Undefined instruction exits matching six authentication-related groups | 14,457,532 | 14,046,809 |
| Supervisor calls | 9,207 | 8,958 |
| Memory fault exits | 5,804 | 5,803 |
| Data read and write callbacks | 35,742,244 | 11,450,612 |
| Of those, untagged addresses in the top 16 MiB below 96 GiB | 23,923,900 | 68,496 |
| Untagged low read callbacks on pages readable but not writable | 10,663,891 | 10,278,546 |

In B, the six groups account for **99.35% of resume events**. Their time share remains unknown. The probe intentionally routes unsupported instructions through an exception. A successful authentication-related exit is ordinary work here. The largest groups were register PAC/AUT (4.91 million), XPAC (3.90 million), HINT encodings (2.78 million) and authenticated returns (1.74 million). No register-only FP/SIMD fallback was observed in these four diagnostic runs.

[The iOS bridge](../iNT/tools/wsm/bridge.rs) and [probe loop](../iNT/tools/wsm/probe.cpp) handle these events outside generated code. Each normal slice enters through `prepare_execution` and leaves through `finish` in [DynarmicCpu](../engines/dynarmic/mod.rs). [Bulk vector transfers](../iNT/tools/wsm/vectors.ps1) still move 32 × 16 bytes each way. Saving 100 ns on each of 14.46 million events would save about 1.45 s if the event count stayed constant. This is a sensitivity calculation. To close the whole gap, translation, memory and other costs also need direct measurement.

The next probe should keep the CPU state resident for common authenticated operations and call the **same** [iOS authentication implementation](../iNT/src/execution/pauth.hpp). Start with a register operation, then measure returns. Verify all side effects, failures and the exact resume PC against the existing host. WSM's [macOS instruction policy](../engines/dynarmic/arm64e.rs) has different semantics. Never omit authentication, duplicate a side effect on fallback or restart the application on another backend.

## How much could this help a game?

Two historical application recordings illustrate the range. Neither ran Dynarmic. No game was launched for this study.

**Subway Surf** illustrates a workload with several long delays per frame. The local `play1` trace and its saved gameplay index agreed on all 687 submission timestamps for IDs 728–1414. [The frame inspector](ios-frame-profile.md) reported 686 consecutive intervals, all with D3D12 paints. This older instrumented recording has no matching run on the study builds. Scene mix, background load and the precise host revision were uncontrolled. Raw application logs remain private.

| Mean time per submission interval | ms | Share |
|---|---:|---:|
| Executing translated guest code | 314.985 | 80.92% |
| Generating translations | 0.128 | 0.033% |
| Scheduler excluding explicit waits | 39.676 | 10.19% |
| Other traps | 32.720 | 8.41% |
| Metal bridge | 1.498 | 0.38% |
| Outside the above, including zero explicit wait | 0.243 | 0.06% |
| Total | 389.249 | 100% |

Holding the rest of each interval fixed, use `T_new = T − E + E / speedup`, where E is guest execution. At 2× guest speed the recorded average would move from 2.57 to **4.31 submissions/s**. At 5× it would reach 7.29. Even removing all guest execution leaves 74.26 ms on average, equivalent to **13.47 submissions/s**. Every recorded interval had more than 16.67 ms left. The model is conditional. Scheduler and trap costs can change with execution speed, and profiling adds overhead. This is neither a present-day FPS estimate nor a hardware limit. Investigate scheduling and trap time alongside generated code.

**Phigros** shows why scene selection matters. In the [1920 × 1200 application run](ios-menu-df36bdb.csv) labeled `fullnew`, the chapter menu averaged 49.995 ms of guest execution, selection 24.370 ms and the chart 9.040 ms. The label identifies a window and plug-in configuration. Even with zero other work the chapter menu would need roughly 3× faster guest execution just to fit 16.67 ms. At the longest transition into chapters, 3,064 ms in guest execution coincided with 3,087 ms in other traps. Target individual scenes and report p95 frame gaps. [Earlier paired A64 and TLB work](ios-phigros-arm64-6f51112.csv) already improved some scenes inside Unicorn. Keep that as a competing route.

**System Mode** needs a separate trial. There is no new boot result. The existing [iDroid Lite study](../iNT/docs/jit-2/lite.md) measured the first nearly black GPU panel under memory pressure. It did not establish an interactive desktop. A replacement would have to preserve cross-worker code reuse, invalidation, scheduling and memory limits. The application timings give no estimate of Lite startup. Any future comparison must use matched volumes and GPU settings, select iDroid explicitly and check `serviceProfile` in every report.

## Engineering decision and next experiment

Keep a complete switch at P3. Move profiling and a limited hot-block experiment forward because the measurements identify specific bottlenecks.

| Option | Potential benefit | Main cost | Recommendation |
|---|---|---|---|
| Specialize existing Unicorn code generation | Keep the current loader, scheduler, faults and code cache while improving measured loops | More upstream patch maintenance, limited block-wide register reuse | First choice for the next application performance change |
| Improve the separate Dynarmic host | Test an existing optimizer and reuse the WSM investment | Authentication exits, memory slow paths, first-visit cost and semantic coverage | Keep as a challenger and differential test host |
| Recompile selected hot regions | Amortize a more expensive optimizer over repeated frames | State maps, interruptible exits, code invalidation and crossings between engines | Prototype only after measuring stable regions |
| Write a new A64 decoder, optimizer and x64 emitter | Full control over generated code | Duplicates instruction coverage and verification work before any application gain | Defer |

1. **Measure where time is going.** Record time per exit category, generated bytes, cold and repeated translation, TLB misses and callback traffic. In Unity, separate menu transitions from sustained play. In UIKit, separate launch, first callback and settled paint. Keep logging out of timing runs. For Subway Surf, attribute scheduler work and Mach traps before setting an FPS expectation.
2. **Run two small independent experiments.** In the probe, measure the cost of a register-only authenticated operation with resident state, then test a permission-aware read path. In Unicorn, try keeping consecutive widening or FMA operations in x64 vector registers across a hot basic block. Compare with the same guest values and FP flags. A selective optimizer must earn back compilation and state-transfer costs. If saving 5 ns per visit costs 20 μs to compile, at least 4,000 visits are needed before net savings. These are illustrative inputs. [HQEMU research](https://www.computer.org/csdl/journal/td/2014/03/ttd2014030622/13rRUxYIN3S) supports measuring translation overhead separately from code quality. Its x86 benchmarks do not predict WSApple performance.
3. **Keep a single owner for guest state.** Choose the host before launch. For any later hot-region design, start with register-only blocks, end at unsupported operations and resume at a precise guest PC. Check signal and instruction budgets, executable-page revisions and FP state. Test self-modifying code, permission revocation, aliases, atomic ordering and fault restart before extending to memory. The [probe's CASP handling](../iNT/tools/wsm/bridge.rs) serializes within one guest CPU and does not establish cross-process atomicity.
4. **Use application outcomes to decide.** For a broader trial, I would require two representative workloads to show at least 15% lower p95 frame or interaction time over 10 or more randomized pairs, with matched images and events, no functional failures and no more than 5% regression in launch time or peak commit. Measure identical-host variation first and increase the sample if that variation obscures the effect. These are proposed engineering thresholds. None has been met by this study. Keep system acceptance separate.

## Reproduction and scope

Measurements were made on 2027-01-02 UTC+08:00, Intel Core Ultra 5 225H, x64 Windows 11 Pro build 26300, PowerShell 7.7, Zig 0.14.1. Windows 10 22H2 remains untested here. Host sources and the rebuilt guest UIKit bridge came from an isolated archive of `3ea7fca85d0d7a81c38154ac664abc118bcaa91f`. Later concurrent main-branch changes were excluded. Both C++ hosts used the same cached patched Unicorn archive and headers. The release Rust bridge was rebuilt with the existing prepared native libraries for [Dynarmic fa4b9619](../tools/wsm/sources.lock). The standard bridge and the isolated 37-bit build each passed 10 Rust tests. The offline comparison also exercised limits, memory, IPC, authenticated calls and FP16. The comparison's timed case now checks the explicit Unicorn deadline and the probe's generic budget error separately.

[Raw timings](ios-arm64-backend.csv) use A, B and C consistently. Kernels used affinity mask 64 and guest CNTPCT deltas divided by each guest's CNTFRQ (62.5 MHz on A and 24 MHz on B/C). The application timer used Python's host monotonic performance counter. The primary `apps-abc` series used the same affinity mask, with ABC, CBA, BAC, CAB, BCA, ACB for each case. `apps-ab` and `apps-bc` were preliminary unpinned ABBA runs, four launches per host per workload. Their respective TapLamp medians were 4.693/12.600 s and 11.168/9.508 s. Do not pool those series. Background builds and other processes were active and OS file caches were not cleared. The small samples describe this machine.

SHA-256 prefixes identify the tested files. A host `9F4C2F10FD345902`, B/C host `7877A0EE8311746A`, B DLL `E695CDB41068557F`, C DLL `0B8F00005362CFA3`, Unicorn archive `CB1A147D5383F7F1`, UIKit `DC1A18D1D7D081FF`, Foundation `B5A235B9308EAB27`, TapLamp IPA `36BF44529C7FD22C`. The RGB hash is recorded for every TapLamp row.

After [building the hosts and fixtures](../iNT/tools/wsm/README.md), run these commands from the repository root with PowerShell 7. Supply a trusted application sysroot as `$sysroot` for the optional application checks. To match the original revision, carry the new study files and updated comparison into a clean copy of that revision.

```powershell
$py = 'iNT/.venv/Scripts/python.exe'
$zigDir = 'iNT/.venv/Lib/site-packages/ziglang'
$zig = "$zigDir/zig.exe"
$out = 'iNT/build/wsm-kernels'
& $zig cc -target aarch64-ios -c -O2 -Wall -Wextra -ffreestanding -mno-red-zone `
    -fno-stack-protector iNT/tools/wsm/kernels.c -o "$out.o"
& $zig build-exe "$out.o" -target aarch64-ios "-L$zigDir/lib/libc/darwin" `
    -fentry=_main -fno-compiler-rt "-femit-bin=$out"
& $py -B iNT/tools/wsm/compare.py
& $py -B iNT/tools/wsm/benchmark.py --kernels $out --blocks 6
& $py -B iNT/tools/wsm/benchmark.py --sysroot $sysroot --blocks 2
```

For C, build a separate copy with only the page-table bit count changed in `core/ipc/src/vm.rs`. Place its DLL beside a separate copy of the B executable. In the [runner](../iNT/tools/wsm/benchmark.py), pass that executable as `--variant` alongside A and B to run all six orders. For a B/C block, pass B as `--control` and C as `--probe`. Relabel the resulting local A/B columns to B/C when consolidating. To pin the workload, set the process affinity of a dedicated PowerShell process before launching Python. Mask 64 requires logical CPU 6 to be available.

For the separate count-only runs, increment counters at `cb_memory_read_code`, each data read/write callback and `probe_resume` in private build copies. Classify each returned StepExit once. For undefined instructions, match HINT, register, branch, return, authenticated load and strip masks in the iOS authentication handler. Leave remaining encodings unclassified. For each data callback, check for a top-byte tag first, then the top 16 MiB below the iOS boundary, other addresses at or above 32 GiB, low pages with read and no write permission, and finally other low addresses. Use the same buckets for both widths. The top range is a proxy for stack traffic. These counters include slow paths and faults, and omit inline accesses. Compare count builds separately from timers.

No firmware, private logs, binaries or runtime defaults are included in this change.
