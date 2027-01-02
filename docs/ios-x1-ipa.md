# First X1 lookup region in two real IPAs

This historical study uses the region files at `96d55fb`. See the [P1–P4 follow-up](ios-x1-native.md) for direct x64 emission, dispatch and persistent caching on a newer base.

On 2027-01-02, X1 had the lowest median elapsed time on Calculator. The WSM fork led every FileManager round. Keep X1 opt-in while we measure where the time goes.

Each time is the median of six fresh launches, in seconds. The deltas use `100 × (X1 median / comparison median − 1)`. Negative means less elapsed time. The final column comes from separate diagnostic runs.

| IPA and verified action | U · Unicorn | R · X1 on Unicorn | W · WSM fork | X1 vs U | X1 vs W | Fused traversals |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Calculator 1.1.1 (3) · 7 + 5 = 12 | 12.082 | **11.619** | 11.893 | −3.83% | −2.30% | 217,983 |
| FileManager 1.3.3 (27) · My Files → Settings | 20.627 | 20.322 | **18.322** | −1.48% | +10.91% | 660,356 |

All [36 timed launches](ios-x1-ipa.csv) matched their expected final frame. In Calculator, X1 finished ahead of U in five rounds and W in five. The ranges overlap substantially, with U at 11.22–12.38 s, R at 10.93–12.55 s and W at 11.64–12.89 s. In FileManager, X1 finished ahead of U in four rounds and W in none. The ranges were 18.82–21.36 s, 19.40–21.09 s and 17.90–19.71 s respectively. The median of the six within-round X1/U time changes was −3.53% for Calculator and −0.76% for FileManager. With only six rounds and this much variation, the small X1 advantages over U need replication.

FileManager exercised the region about three times as often as Calculator and still trailed W by 2.00 s. For the next experiment, separate first-translation cost from repeated execution and UIKit rendering, then compare repeated input in an already running process. Use duplicate baseline runs to estimate noise before extending the compiler to a second region.

## What ran

- U is iNT's Windows x64 host at `307b0f36b7a47f94958c962c2a248040e92781b9`. It uses [Unicorn 2.1.4](https://github.com/unicorn-engine/unicorn/releases/tag/2.1.4) at `8028ec4` with the project patches, including register forwarding, paired memory operations and guarded indirect links.
- R uses that same base with the opt-in [X1 compiler](../iNT/tools/experiments/region/lookup.inc). X1 recognizes a control-flow shape and emits TCG operations. Unicorn still handles ordinary instructions, x64 code generation, guest memory, faults and scheduling. This is the first integrated specialization. It does not establish the performance of a standalone JIT.
- W uses the Dynarmic [revision pinned by WSM](https://github.com/teamCreating/wsm/tree/d3c26310fa4c2d42900e952988d1a53e191466a5/vendor), [yushu789/dynarmic f731984](https://github.com/yushu789/dynarmic/commit/f73198472ce627e58ede463caaacba3558f4741c), with the iNT Rust bridge, JIT authentication callbacks and a 37-bit fast page table. This was the strongest WSM configuration from the [prior comparison](ios-arm64-backend.md#six-way-comparison-with-the-wsm-fork). It costs 48 MiB more page table space than the 35-bit configuration. Only the isolated probe used the wider table. This comparison includes differences in the VM and bridge.
- All three used Zig 0.14.1, optimized x64 hosts, one iOS 27.3 24C69 sysroot and the same frozen UIKit runtime. The later window reuse and desktop composition changes at `c816612` and `abb5650` are excluded. SHA-256 prefixes for this run were `5BA85A53E80F1F06` for UIKit, `A3D36456DC2AC8E1` for U, `1138FF6C66F73F81` for R, `397B98F82644983B` for W and `1F0DDF3CA9184188` for the W DLL.

## What X1 compiled

The prior [offline probe](../iNT/tools/experiments/region/README.md) identified a short Objective-C method lookup loop. The live translator checks instructions, register relationships and a backwards edge on one resident executable page. It embeds no app identity, symbol address or selector value. Counts include any site satisfying the decoder.

1. The ordinary translator performs the post-indexed pair load, compare and conditional branch. A hit keeps the normal fall-through. The load keeps its original fault PC.
2. On a mismatch, X1 checks for an empty key and sufficient budget for both following blocks. If a check fails it resumes the original guest at the conditional zero test. Otherwise it charges two block entries and three guest instructions, computes the bound comparison including NZCV, and links back to the load or leaves at the wrap PC. The region never follows the indirect call.
3. The [integration patch](../iNT/tools/experiments/region/lookup.patch) extends code dependency tracking through the last branch without increasing the entry instruction count. Explicit stop PCs, unsupported instrumentation and unavailable code pages prevent specialization.

Separate diagnostic processes recorded 34 region emissions, 253,097 taken mismatch branches and 217,983 fused traversals on Calculator. FileManager recorded 42, 753,364 and 660,356 respectively. Emissions can include retranslations. A traversal avoids two separate block entries. These counts describe executed work, not elapsed time saved. All timing processes had counters disabled. A separate Calculator smoke test with the build script on the newer desktop tree matched the same pixels and recorded 216,610 traversals. Counts can vary between launches and are excluded from the timing statistics.

[The differential suite](../iNT/tools/experiments/region/check.c) compares X1 with an ineligible path in the same library. Its 192 cases vary register allocation, depth, outcome and budget. It compares X0–X17, PC, NZCV, packed budget, poll state, resume and error results for hits, empty slots, wrap and unmapped reads. Additional tests change only the tail and invalidate that range, put the tail on an unmapped page and stop at its first instruction. All passed, as did 18 existing Unicorn fixtures and 11 WSM Rust tests. All three hosts also switched TapLamp from OFF to ON with matching output and pixels in a separate smoke test.

## Measurement boundary

Windows 11 Pro 10.0.26300 x64, Intel Core Ultra 5 225H, affinity mask 64. Each run used a new process, a new app library and a fresh guest home. The [runner](../iNT/tools/experiments/region/benchmark.py) installed the IPA outside the timer. It measured wall time from launching `ipa.py run` through app startup, scripted input, final BMP output and process exit. Pixel verification ran afterwards. Each app used all six orders `URW RWU WUR WRU UWR RUW` so each host occupied each position twice. The OS file cache was left warm between processes. Other workstation activity was possible, including short fixture tests on a separate logical processor. Network, notifyd and shared pasteboard were off. This is Application Mode. The results do not measure sustained FPS, per-tap latency, isolated translation time or a System Mode boot.

The two reference frames were visually checked for the numeric result and the Settings page. The runner requires the full 390 × 844 RGB hash, successful exit and no unexpected output. Every run logged one permission error writing guest saved application state. Each Settings run also reported a missing SFUIRounded-Semibold font with fallback to LastResort. These shared issues limit what the frame match proves about persistence and font fidelity.

## Reproduce

Use the [release IPAs and workspace instructions](phase5b-ios.md) with the same sysroot. The archive SHA-256 values are `7C309A4575F10F05F0A97E6E4459182D68256620759DCACD5E93C98D1FADC662` for Calculator and `F2A87E96163EA0B581B15EFE54D143D83547C18332CBA24A5F8CEC81274760D1` for FileManager. Keep the inputs and any derived firmware data local.

Run `./iNT/build.ps1 -Test` then `pwsh -NoProfile -File iNT/tools/experiments/region/build.ps1` from the repo root. To match the historical runtime, apply only this experiment's build and region files to the pinned base above. Build the [WSM host](../iNT/tools/wsm/README.md) in an isolated copy with `PAGE_TABLE_ADDR_BITS` set to 37 in `core/ipc/src/vm.rs` and `pwsh -NoProfile -File iNT/tools/wsm/build.ps1 -JitAuth`. Keep the matching DLL beside the probe. A regular `-JitAuth` build in the main tree uses the narrower table.

In a fresh PowerShell 7 process, set `$calculator`, `$fileManager`, `$sysroot` and `$probe` to the two IPAs, the sysroot directory and the isolated probe executable. Then run

```powershell
$py = 'iNT/.venv/Scripts/python.exe'
$bench = @('-B', 'iNT/tools/experiments/region/benchmark.py',
    '--unicorn', 'iNT/build/iuwp.exe', '--region', 'iNT/build/x1-region/iuwp.exe',
    '--wsm', $probe, '--sysroot', $sysroot)
$calc = @('--ipa', $calculator, '--tap', '0.138,0.602', '--tap', '0.861,0.825',
    '--tap', '0.379,0.713', '--tap', '0.861,0.936',
    '--rgb', 'ebd92ba315398c07300d34a41f00cca3ba4c75ee6e6fb894fdac36adf40ccad5')
$files = @('--ipa', $fileManager, '--tap', '0.833,0.965',
    '--rgb', '1e0bffa4edfc91be5d1888404c56dbe78f725c5ff730398a257315bbd043b73d')
[Diagnostics.Process]::GetCurrentProcess().ProcessorAffinity = 64
& $py @bench @calc --diagnostic
& $py @bench @files --diagnostic
& $py @bench @calc > calculator.csv
& $py @bench @files > filemanager.csv
```

The runner emits one row per process. The archived file combines both timed outputs and omits the three empty diagnostic columns. If the runtime or content changes, inspect the new reference frames before using a different digest.
