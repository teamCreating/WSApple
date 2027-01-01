# Windows x64 iOS startup measurements

Use [Lite (iDroid)](ios-system-mode.md) for both sides of every System Mode comparison. Check that each boot report records `serviceProfile` as `idroid`. Full service measurements are historical and excluded from the Lite baseline.

Run from the repository root after building the Rust workspace tools, the
iNT test host and the system bridge. Pass the same local inputs to both builds.
Use an application workspace prepared from the same firmware build as the
boot-capable root. Keep host-specific DLLs beside each executable.

```powershell
$common = @('--workspace', $workspace, '--boot-root', $system,
    '--calculator', $calculator, '--filemanager', $filemanager, '--repeat', '3')
$py = 'iNT/.venv/Scripts/python.exe'
& $py -B integration/ios_startup.py @common --host $oldHost --tool $oldTool --output before.json
& $py -B integration/ios_startup.py @common --host $newHost --tool $newTool --output after.json --baseline before.json
```

Select stages with `--groups verify app boot`. The comparison prints the percent
change of each median. Negative values are faster. Add `--max-regression-pct N`
to fail a run when a median grows by more than N percent. Use separate output
paths. A failed measurement has `complete: false` and cannot be a baseline.
Run the offline parser and comparison tests with
`./test.ps1 -Suite Phase5Infra -Case phase5-startup`.

- **verify_ms** times the full CLI invocation including process creation and JSON
  output. A new workspace window runs the same inventory check. The standalone
  boot collector takes a system root directly.
- **images_ms** measures collector start to the last observed target image
  (SpringBoard and backboardd). The observer polls worker logs at 50 ms intervals.
  Both images and launchd must pass the existing collector checks. The default
  observation budget is 60 seconds and three billion instructions. Budget exits
  are recorded explicitly and count only for the image milestone. This check
  does not assert service readiness, a panel frame or a completed boot.
- **guest_ms** uses the Unicorn execution clock through the first guest UIKit
  submission on a private desktop. The translation and interrupt counters are
  included in guest time. **visible_ms** starts before native process creation
  and also waits for a nonuniform client after submission. Neither metric includes
  installation, desktop setup, shell activation or firmware verification.
- **execution_ms** is emulation time less translation and interrupt time. It
  includes dispatch, generated code, helpers and time preempted in that interval.
  **wait_ms** is part of scheduler time.
- **process_cpu_ms** includes kernel and user time from host process creation
  to observation of the marker. **peak_commit_mib** records peak process
  commit at that observation. The observer polls every 20 ms and can be delayed
  under load. These process counters have a different start and end from the
  guest clock.

For diagnostic runs, add `--groups app --profile-dispatch`. Each sample then
reports direct cache hits, fallback hits and exits for each kind of indirect
branch, plus outer-loop lookups, misses and link attempts. Diagnostic blocks
execute different helpers. The comparison rejects a baseline collected with a
different dispatch setting.

Each trial starts a new process and a fresh data directory. The Windows file
cache is left intact. Keep the machine idle, record background workload and
repeat with reversed order before attributing small differences to a change.

## 24C69 measurements on Windows x64

Compared the release tools at `1f59abf` with the new verifier and translated
iOS host on a Core Ultra 5 225H, Windows build 26300. Kept the same guest
images, UIKit bridge and application assets. Times below are milliseconds.
A is the original build and B is the candidate. The CLI and host clocks
cover different parts of the launch and should not be summed.

| Measurement | Order | Samples per build | A median | B median | Change |
| --- | --- | ---: | ---: | ---: | ---: |
| Full workspace verification | ABBA × 3 | 6 | 3096.5 | 2121.2 | −31.5% |
| Native `--check-system` | ABBA × 6 | 12 | 101.0 | 93.2 | −7.7% |
| 5A target images | AB | 1 | 24717 | 19681 | −20.4% |
| Calculator first submission | ABBA BAAB | 4 | 7769.6 | 9130.7 | +17.5% |
| FileManager first submission | ABBA BAAB | 4 | 12669.7 | 11720.5 | −7.5% |

The CLI verified all 87 caches (6,423,150,592 bytes) on every trial. Each
new process still verifies full content. The verifier streams its header bytes
into the digest and processes up to eight independent members concurrently.
The host batches subcache descriptors and reads adjacent header fields together.
For this particular layout, counting read calls in the discovery loops gives
670 before and 111 after. These counts are estimates based on the source and cache
layout. They do not measure operating system I/O.

5A observed SpringBoard and backboardd at 17.14 and 24.72 seconds on A, and
12.13 and 19.68 seconds on B. Both runs returned 125 after image verification.
A reached the time budget and B the instruction budget. One pair does not
establish a boot speedup or a working home screen.

The first 5B series was sensitive to background load. Calculator on A alone
ranged from 5.62 to 15.38 seconds. Keep the mixed results above when evaluating
the more controlled run below.

Four additional pairs ran A and B concurrently on separate private desktops.
Only the benchmark processes used fixed affinity. A ran on logical processors
10, 11, 11, 10 and B on 11, 10, 10, 11. The last column takes the median
of the four within-pair percentage changes. It differs from the percentage
change of the two column medians, especially under variable load.

| First submission | A median (ms) | B median (ms) | Within-pair changes | Median paired change |
| --- | ---: | ---: | --- | ---: |
| Calculator | 13774.3 | 14250.9 | −1.6%, +13.6%, −5.1%, +0.1% | −0.8% |
| FileManager | 10860.0 | 11295.8 | +18.4%, −1.5%, −8.7%, +5.4% | +1.9% |

The shared runtime reuses the lookup for a newly mapped cache page during
TLB fill and batches syscall result register writes. Neither application
showed a consistent first-submission improvement. The translation counters
also do not establish a speedup. These changes leave Unicorn code generation
and the lifetime of translated blocks unchanged.

[Individual measurements](ios-startup-24C69.csv) include all completed
trials in these series. The round number is the execution order within
each series, shared by both builds for simultaneous pairs. Pilot runs
used to select the observation budget are excluded.

## Unicorn block entry on 24C69

The Windows x64 A build is `86aab0d` (host SHA-256 prefix `310959a7`).
B is the release host with the shared budget callback and x64 code generator
(prefix `8deeb0d`). Both used the same iOS 24C69 files, UIKit bridge, app
releases and display options on a Core Ultra 5 225H, Windows build 26300.
Each trial started a fresh guest process and data directory. The Windows
file cache was left intact. The [48 individual app measurements](ios-unicorn-86aab0d.csv)
include an intermediate build, the complete sequential series and the pairs.

### Where time goes

A separate dispatch profile of A counted 15,366,622 indirect lookups for
Calculator and 32,631,914 for FileManager through first submission. The
first lookup tier hit 94.2% and 95.0% respectively. Translation took 1.54 s
of 5.62 s and 2.19 s of 9.03 s, with 286,872 and 374,753 generated blocks.
Dispatch instrumentation changes generated code, so those times are excluded
from the comparisons below.

Every translated block checked a fixed instruction and block allowance.
The x64 generator now emits the check before the first guest instruction,
when no temporary registers are live. This avoids putting the check,
conditional callback and join through the optimizer and register allocator.
The slow path still publishes the block PC and invokes the same budget and
exit logic. ARM64 hosts keep the portable IR sequence. On both hosts, the
permanent callback now belongs to the engine. Only removable hooks need a
per-block record for invalidation. Phase 5A workers and Phase 5B apps use the
same implementation. No generated code is shared across processes.

### Timing under variable background load

The initial x64 emitter alone (`poll`, ABBA, two samples per build) reduced
median translation time by 13.1% and 15.7% and first submission time by
4.3% and 7.0% for Calculator and FileManager respectively. This pilot still
used the old removable hook. Its process counters were unavailable.

The complete sequential series (`app`, ABBA BAAB ABBA, six samples per
build) showed slower first submissions. Calculator went from 8.67 to 10.38 s
(+19.7%) and FileManager from 12.46 to 15.07 s (+20.9%). A compiler ran
during the first quartet. Load also varied in the second and third quartets.
FileManager on A ranged from 9.10 to 29.36 s. All samples remain in the CSV.

To compare the same periods of load, four pairs (`paired`) ran on separate
private desktops at the same time. Only the benchmark processes were pinned.
A used logical processors 10, 11, 11, 10 and B used the opposite order.
The times below are milliseconds. The last column is the median of the four
within-pair percentage changes. It can differ from the ratio of medians.

| App and measure | A median | B median | Median paired change |
| --- | ---: | ---: | ---: |
| Calculator first submission | 10060.9 | 9528.4 | −8.7% |
| Calculator visible content | 10421.9 | 9900.6 | −9.0% |
| Calculator translation | 3438.7 | 2809.7 | −19.9% |
| Calculator execution and dispatch | 5785.0 | 5825.8 | −3.1% |
| Calculator process CPU | 7500.0 | 6796.9 | −11.5% |
| Calculator peak commit (MiB) | 592.6 | 571.9 | −3.5% |
| FileManager first submission | 18491.6 | 17883.0 | −6.1% |
| FileManager visible content | 18880.0 | 18319.9 | −5.5% |
| FileManager translation | 5095.9 | 4143.3 | −17.4% |
| FileManager execution and dispatch | 12316.3 | 12554.3 | −1.3% |
| FileManager process CPU | 12351.6 | 11382.8 | −6.6% |
| FileManager peak commit (MiB) | 705.2 | 677.6 | −3.9% |

Translation, process CPU and peak commit fell in all eight app pairs.
First submission improved in three Calculator pairs and two FileManager
pairs. Individual changes ranged from −20.0% to +11.8% for Calculator and
−17.2% to +10.9% for FileManager. These measurements support cheaper
translation. Startup latency and execution time still vary with scheduling.

### First translation and replay

A local Windows x64 test mapped 131,072 consecutive two-instruction blocks
(`add x0, x0, #1` followed by a direct branch to the following block).
Each process traversed the range once, then replayed it 16 times with the
same engine. The poll verified and reset the two counters every 16,384
blocks. Each run checked the final X0 and budget. The original used the
registered block hook and B used the permanent callback.

For each build, six fresh processes ran in ABBA BAAB ABBA order.
`QueryProcessCycleTime` deltas divided by the number of blocks gave these
medians. These synthetic costs include dispatch and instruction execution.

| Scheduling | First pass A | First pass B | Replay A | Replay B |
| --- | ---: | ---: | ---: | ---: |
| Default | 15888.7 | 9308.7 | 252.6 | 252.3 |
| Logical processor 10 | 18576.6 | 12515.1 | 207.4 | 210.2 |

The first pass fell by 41.4% and 32.6%, while replay changed by −0.1%
and +1.3%. The short synthetic blocks emphasize entry costs. Use the real
apps above to evaluate startup latency.

### Shared Phase 5A path

A single A then B pair used the 24C69 boot root, 64 workers at most,
a 90 s limit and three billion instructions per run. A observed SpringBoard
at 7.44 s and backboardd at 12.00 s. B observed them at 6.41 s and 10.00 s.
Both runs verified launchd and both target images. After that checkpoint A
returned 125 at the time limit and B returned 125 at the instruction limit.
The 16.7% difference in image milestone time is a single observation.
It does not measure home screen readiness or establish a repeatable gain.

## Shared return dispatch and x64 block entry on 24C69

Both Phase 5 engines use the same Unicorn build. The A64 jump cache
uses 65,536 pointers per CPU instead of 32,768 (+256 KiB on x64).
The aligned PC is folded in chunks of the cache width. Page offsets
still vary only in the low bits covered by page invalidation. Code-page
write protection checks only populated MMU modes, retaining main and
victim table checks within each dirty mode. The x64 entry poll emits
accumulator-immediate ADD and TEST, saving two bytes per block before
alignment. Both counters and the asynchronous exit flag remain checked.

In separate profiled launches the RET fast fraction, excluding explicit
exits, rose from 93.862% to 94.357% in Calculator and from 94.171% to
94.924% in FileManager. RET fallbacks fell from 553,748 to 501,402 and
from 1,064,169 to 926,756 respectively. Explicit exits changed from
113,513 to 113,503 and from 156,946 to 157,011.

[Startup observations](ios-dispatch-948c444.csv) use identical 948c444
frontends with baseline and candidate archives, no dispatch profiling,
one process per logical processor 10 and 11 and an ABBA then BAAB crossover
on processor 10. Times are medians in ms over eight concurrent pairs.

| App | Visible A → B | Translation A → B | Execution A → B | Process CPU A → B |
| --- | ---: | ---: | ---: | ---: |
| Calculator | 4692.39 → 4636.92 | 1233.58 → 1194.35 | 2761.98 → 2710.18 | 3898.44 → 3937.50 |
| FileManager | 7549.48 → 7623.47 | 1662.15 → 1672.99 | 5116.43 → 5061.72 | 6195.31 → 6078.12 |

Calculator became visible sooner in seven pairs. FileManager split four
and four, with a 1.0% higher median. Its interrupt median increased from
504.36 to 536.76 ms. The second set overlapped diagnostic compilation and
a separate game launch. The first four alone showed −1.4% and +2.2%
respectively. These small samples show no consistent overall wall-time
gain across apps. On the two game sessions below, the elapsed time from
opening the trace immediately before launch to creating the first Metal
BMP was about 15.37 vs 15.22 s (filesystem timestamps, one observation
per build). This includes splash content and excludes staging.

## Real chart input on 24C69

Phigros 4.2.0 build 5 ran offline with a fresh private copy of the same
home per trial, Legacy Chapters → Bonus Time → EZ Lv.3. The x64 diagnostic
hosts shared the 948c444 frontend and GPU library. Only the Unicorn archive
changed. Capture used 720 × 1280 display settings, 1280 × 720 landscape
Metal readback, trace and shared WASAPI. These costs are included. This
experiment does not measure the later DXGI window path, physical touch
hardware, scanout or speaker propagation.

A local harness observed downscaled 640 × 360 captures, located notes near
the judgement line and queued down/up events through PointerQueue on the
next submitted drawable. Time zero precedes queue insertion, excluding
image analysis. The test did not inject scores or change game logic. The
guest poll is the first delivery to the input bridge. A successful judgement
must have happened between that poll and the first captured hit effect
for a correctly attributed tap. No timestamp inside the game's scoring code
was available. The score display can lag the effect. For example B input 4
on drawable 981 produced a gold ring on 982 and a score of 4673 on 983.

[Per-hit data](ios-phigros-948c444.csv) includes 74 A and 71 B candidates.
Require a gain of over 150 gold pixels near contact on the very next frame
and over 60 changed score pixels within three frames, before another tap
and within 400 ms. At 640 × 360 the score mask is red > 185 in
[540,630) × [10,30), and the contact mask spans ±55 by ±54 pixels with
R > 140, R − B > 32, G − B > 22. This selects prompt, visually confirmed
responses. Slow, missed, overlapping and non-gold notes can be excluded,
so these tails cannot represent all touches. Each build ran once and
observations within a session are correlated.

Match each A candidate to the nearest B by the first audio block written
after delivery relative to track onset (256 frames per block at 48 kHz).
Accept at most 22 blocks and 10 horizontal pixels of separation, without
reusing B. These are approximate note matches. Blank pair IDs are excluded.
The 61 pairs give the following milliseconds from enqueue, median / p95.

| Observation | A | B |
| --- | ---: | ---: |
| Guest input poll | 2.77 / 3.75 | 2.78 / 3.98 |
| Captured hit effect | 66.04 / 80.11 | 61.31 / 79.70 |
| Captured score change | 129.87 / 148.98 | 125.38 / 149.42 |
| First successful mixed write after poll | 4.39 / 6.01 | 4.16 / 5.58 |
| Queue duration before that write | 122.00 / 130.00 | 126.67 / 130.67 |

Queue duration is padding in frames divided by sample rate, independent
of the origin of the samples. Neither audio row identifies a hit sound.

The in-game settings showed hitsound enabled, chart offset 0 ms and
DSP buffer 256. The diagnostic build reduced each stereo buffer to the
maximum absolute sample rounded to five decimal places. From music onset
A and B had identical peaks for the first 19,002 blocks (101.34 s).
A third run with zero gameplay inputs and zero score matched the first
12,739 blocks exactly. After an eight-block discontinuity and two
transition blocks in that run, its peaks again matched through block
19,001 (zero-based). The control ran alongside other diagnostics, so only
its signal content was compared. Equal peaks do not prove equal samples.
No hit-specific onset can be inferred from these default-mix traces.

The standard host now reports indexed tap enqueue, guest poll and the
next nonempty accepted audio write during traced Metal-only capture.
`integration/ios_metal_audio.py` also pairs the first subsequent captured
drawable. These are transport observations. The local diagnostic hosts
add per-frame image sampling, interactive test input and per-buffer peak
logging. No private game data, captures or audio are included in the CSV.

### Reduced music control

In a separate private home we moved Music Volume to its low end in the
game UI with Hitsound Volume at maximum and hitsounds enabled. A used
a copy of those preferences. The Windows endpoint volume was unchanged.
These runs overlapped other work and test signal content only.

For each visually confirmed tap, take the first 60 accepted blocks after
guest poll (320 ms of stream time). Search ±160 blocks around the same
track position in the no-input run. Fit one gain by least squares for
each offset and select the lowest mean absolute residual. The
[control measurements](ios-phigros-control-948c444.csv) give that offset
and the maximum absolute residual per window in full-scale units.

All 40 A and 42 B windows fit with gain 0.0257266–0.0257331.
Maximum absolute peak residual was 0.0000255. Offsets were +1 block
for A and +1 or +17 for B. Even with the music attenuated, these peaks
do not resolve a separate hit. A per-source timestamp or an identifiable
sound in a synchronized endpoint capture would be needed to report
hit-audio latency. A physical touch-to-sound test also requires an
external synchronized input and acoustic reference. Do not substitute
the next mixed buffer or synthesize a host sound for this measurement.

### Replaying capture timings

On an isolated test installation, add `--frames 43 --tap-at 31 0.48,0.49`
to the existing Metal audio evidence command to exercise a single tap.
Repeat `--tap-at` in increasing order for more inputs. Adjust
`--timeout-ms` for long runs. These indices count Metal drawables while
the input queue is empty. The host can render additional frames before
the guest drains a tap. Inspect the actual drawable in each reported row.
The final host smoke run delivered the tap at 3.527 ms, wrote the next
mixed buffer at 6.867 ms and captured the next drawable at 113.657 ms.
It finished at drawable 45. This smoke run checks the transport only.
Use a disposable home since scripted taps can change application state.

See the [Metal and guest CPU frame inspector](ios-frame-profile.md) for playback stutter analysis.
