# Metal and guest CPU frame inspector

Set `IUWP_PROFILE_FRAMES=1` on the Windows host running an iOS Metal workload
with Unicorn. Redirect that host's stderr to a file. The variable is opt-in
and ordinary startup benchmarks clear it. No guest modification or full
syscall trace is required. Use one app run per log. Keep diagnostic logs
local because the app can write private content to stderr.

For Application Mode software windows, use `IUWP_PROFILE_FRAMES=all` to
include bitmap submissions alongside Metal drawables. Combine this with
`--guest-env IUWP_FRAME_TIMING=1` to separate the delay between release
and composition from actual painting. A submitted bitmap can still be a
loading screen. Verify the target page visually before reporting latency.

```powershell
$env:IUWP_PROFILE_FRAMES = '1'
# Run the usual iOS Metal window command with 2> frames.log
# Close the app before analyzing the completed recording.
Remove-Item Env:IUWP_PROFILE_FRAMES
iNT/.venv/Scripts/python.exe -B integration/ios_frame_profile.py frames.log --first 641 --last 2527 --csv frames.csv --html frames.html > summary.json
```

Use fresh output names. Omit the range to include all consecutive intervals.
Choose a specific frame budget with `--threshold-ms`. The default marks
intervals strictly above 1.5 times the median of the selected range.
This relative rule can miss consistently low throughput. The inspector
includes FPS and absolute frame times for that reason. Use the slider or
the ranked list of slow frames to inspect one interval. The CLI JSON
includes per-command totals, call counts, payload sizes and maximum call
times, the top sampled pages and separate slow-frame distributions.

## Measurement boundaries

* `iNTFrame` records cumulative monotonic nanoseconds and counters at
  entry to each profiled submission. Frame N measures N−1 to N, including any
  previous blocking submission. The first frame has no preceding interval.
  A missing record breaks the series. The tool skips the gap.
* Execution is emulator wall time less translation and traps. Scheduler
  waits are split out. The residual outside the emulator and scheduler
  is reported separately. Thread preemption and instrumentation can
  increase wall time. This is not an instruction-level CPU utilization trace.
* `iNTFramePC` samples a guest block entry at most once per 2 ms using
  existing budget checks. Samples after a wait can overrepresent the
  next active page. Cache attribution uses the preceding dyld image.
  Other addresses are grouped by guest page for that run. Page addresses
  may move across launches. No function symbols are inferred.
* `iNTMetal` counts synchronous bridge calls, including driver waits.
  Snapshot, clear and command payloads are accounted separately.
  Bytes describe the bridge arguments, not physical GPU bus traffic.
  Metal wall time is deducted from trap time. There are no hardware
  GPU timestamps. `iNTLongTrap` labels calls taking at least 1 ms,
  excluding calls crossing a presentation boundary. These calls can
  include Metal work and must not be added to the interval breakdown.
* `iNTPaint` associates the first successful Windows paint with the
  originating submission. Repaints do not inflate the count. Unobserved
  submissions may be coalesced or captured without a window. Paint time
  overlaps the guest thread and does not measure physical scanout.

## Phigros idle playback on 24C69

On x64 with the 021bc45 baseline plus profiling instrumentation, the
installed Phigros 4.2.0 build 5 ran offline on a private Windows desktop,
using a copy of the current home, a 720 × 1280 panel and 1280 × 720 Metal
drawables. Three mouse clicks navigated the menus on submissions 191,
268 and 505. No input was sent during playback. A separate capture run
confirmed 光 HD Lv.7 and a score of zero. The two runs used the same home
snapshot and navigation. Capture and verbose tracing were excluded from
the window benchmark.

[Window intervals](ios-idle-021bc45.csv) cover submissions 641–2527
inclusive. All 1,887 intervals had a D3D12 paint and there were no
sequence gaps. 80.039 seconds gave 23.58 submissions/s. 59 intervals
exceeded 67.0923 ms, 20 exceeded 100 ms, and 1,342 exceeded 33.33 ms.

| Range | Median ms | p95 ms | p99 ms | Max ms | FPS |
| --- | ---: | ---: | ---: | ---: | ---: |
| Entire sample | 44.728 | 55.818 | 100.839 | 194.951 | 23.58 |
| 641–800 | 60.931 | 118.715 | 177.589 | 194.951 | 14.87 |
| 801–2527 | 44.151 | 49.523 | 51.821 | 62.231 | 24.93 |

All 59 relative outliers occurred in the first 10.76 seconds. The later
range is a post-hoc split. It still exceeds a 60 Hz budget. The separate
menu pause at frame 205 took 19.52 seconds, including 10.39 seconds in
guest execution and 8.57 in other traps. It is excluded from playback.

| Mean duration in ms | Other 1,828 frames | 59 slow frames |
| --- | ---: | ---: |
| Entire interval | 40.71 | 95.20 |
| Guest execution | 14.84 | 55.81 |
| Translation | 0.002 | 0.017 |
| Other traps | 4.94 | 16.57 |
| Metal bridge | 7.74 | 10.88 |
| Scheduler wait | 12.78 | 9.91 |
| Window paint (parallel) | 0.41 | 1.30 |

Guest execution accounts for approximately 75% of the difference in
mean interval. Investigate the code already running and the trap workload
first. The worst frame, 718, spent 126.81 ms in execution and 26.86 ms in
Metal, including 17.92 ms in WriteAspect. No translation was recorded on
that frame. Across all frames DrawResident averaged 3.48 ms, WriteAspect
2.55 ms and Scanout 1.26 ms. Each interval carried 3,686,400 bytes in
WriteAspect and 8,394,496 bytes across three StageBuffer calls. Check
which regions actually change before attempting to reduce transfers.
Median scheduler wait in the later range was 16.47 ms, so scheduling
and pacing also merit investigation before targeting a higher steady FPS.

The two leading slow-frame pages were 0x324910000 and 0x324914000
(171 and 131 of 1,878 samples). Across all frames there were 23,672 PC
samples. The first pass predated the additional long-trap labels. Its
CSV leaves those columns empty. The follow-up capture included the
labels, full tracing and BMP output, and overlapped regression tests.
Use it for attribution only.

The verification log mapped UnityFramework executable code at
0x323af8000. Pages 0x32489c000 and 0x3248a000 lie at offsets 0xda4000
and 0xda8000, with 1,356 and 640 of 13,315 samples in intervals 641–1357.
The same adjacent-page pattern appears in the window run, whose module
base was not traced. Function names remain unknown. Among calls lasting
at least 1 ms, mach_msg2_trap accumulated 8,610 ms, VM map 751 ms and
VM deallocate 599 ms. Message handling includes bridge work. These
totals overlap Metal and are specific to the slower diagnostic run.

## Hardware engine counters on Windows

Run `python integration/ios_gpu_engines.py engines.jsonl --pid <host-pid> --seconds 80`
while the target is rendering. For offline analysis omit the PID and use
the same file. The output path must be new for a live capture. When using a
separate rendering worker, monitor the process owning the GPU queue.
For automation, pass a callable returning the latest submitted frame ID
to `record(pid, path, seconds, frame)`. Each JSON line contains elapsed
seconds, the optional frame number and raw WDDM running times in 100 ns
ticks keyed by adapter LUID, physical device and engine.

Match adapter LUIDs against DXGI on the same boot. Use the actual interval
duration, inspect coverage and compare each engine separately. Missing
samples and counter resets break continuity. Engines can overlap. The
counters measure scheduled engine time for the process, including its
presentation work. They cannot isolate a single render pass, measure
shader occupancy or give the time a pixel appeared on the display.

## P0 and P1 on Phigros 4.2.0 build 5

[One-second measurements](ios-idle-e30f4da.csv) cover three 80 s runs of
光 HD Lv.7 on 24C69. Each used a fresh copy of the same local app data,
network off, the same release bridge, x64 Unicorn and a private Windows
desktop with a 1280 x 720 Metal drawable. Only menu controls were clicked.
Time a window of active play with no note input. Baseline and P0 used
the same frame-based navigation. The faster P1 run needed different
menu timing. Discarded one chapter-menu recording. Checked the song,
difficulty and zero score in the P1 window using PrintWindow, which can
itself perturb individual frames. Start points are approximate, without
song-clock alignment. This is one run per variant, not a startup test or
a touch latency measurement.

| Metric | e30f4da | P0 f953982 | P0 + P1 |
|---|---:|---:|---:|
| Submitted frames in range | 650–2361 | 649–3189 | 1602–5518 |
| Consecutive intervals / D3D12 paints | 1712 | 2541 | 3917 |
| Submission FPS | 21.40 | 31.76 | 48.98 |
| Interval P50 / P95 / P99 (ms) | 46.76 / 63.74 / 69.55 | 31.46 / 44.22 / 47.01 | 17.20 / 33.37 / 35.41 |
| Maximum interval (ms) | 106.25 | 51.51 | 47.71 |
| Over 1000/30 ms | 1511 | 468 | 206 |
| Over 50 ms | 451 | 2 | 0 |
| Guest execution mean (ms) | 17.44 | 10.11 | 9.62 |
| Metal bridge mean (ms) | 9.96 | 5.90 | 5.76 |
| Other trap mean (ms) | 5.81 | 1.32 | 1.28 |
| Scheduler wait mean / median (ms) | 13.00 / 14.23 | 13.82 / 13.89 | 3.44 / 0.57 |
| Median TLB fills | 2646 | 247 | 359 |
| 3D busy mean / peak one-second interval (%) | 17.15 / 22.82 | 15.67 / 18.30 | 24.61 / 28.89 |
| 3D busy ms per submitted interval | 8.01 | 4.93 | 5.03 |

DXGI identified the active adapter as Intel Arc 130T (16GB), LUID
0x00000000_0x0000FA40 on this boot. Only physical device 0, engine 0
(3D) accumulated running time for the host PID. All 80 intervals per run
had continuous readings on that engine. Divide total running time by
frame count to estimate per-frame demand. There is no sign of sustained
saturation at this sampling rate. Short GPU stalls remain possible.

P0 removed all 3,686,400 bytes of WriteAspect per interval. VM map and
deallocate disappeared from the list of traps taking at least 1 ms.
The recorded time per interval in long mach_msg2 calls fell from 9.51 to
4.00 then 3.94 ms. These times overlap the Metal measurements.

P1's high-resolution scheduler wait is the largest observed change from
P0. Persistent stage buffers now support uploading a suffix and extending
it within the same commit. The chart still submitted 8,394,496 bytes across
three calls per interval in every run. There was no measured bandwidth
saving for that path. The faster cadence increased TLB fills relative to
P0. Unity printed a JobTempAlloc warning at shutdown in all three runs.

In the final sample 201 of 206 intervals above 1000/30 ms spent over 10 ms
waiting. Mean waits were 13.80 ms in this group versus 2.86 ms elsewhere.
Frame 2151 took 47.71 ms including 18.15 ms waiting, 13.93 ms executing
and 12.74 ms in Metal. Inspect requested deadlines against actual wakes
and presentation timing before changing guest pacing. The timer includes
intentional sleeps. 2593 intervals still exceeded 1000/60 ms.

## Wake deadlines and Vulkan timings

Rebuild the host and the Vulkan bridge together for the additional
IUWP_PROFILE_FRAMES=1 fields. iNTWake reports the count and summed
requested, late and early nanoseconds for deadline waits. Use the effective
deadline after cancellation bounds. Requested plus late minus early
reconstructs the measured waits except for separate suspension handling.
The requested duration includes deliberate application pacing.

iNTGpuTime is emitted from the completion handler of synchronous resident
draws and shared copies. The runtime supplies Vulkan GPU timestamp spans
in nanoseconds. The next iNTWake closes the group for that frame. Use
one host per log. Combined work has a single span for the render and blit.
Missing samples are left blank. The spans exclude work outside those
command buffers, including D3D12 presentation and separate runtime uploads.
They overlap host Metal timing and must not be added to the CPU stack.

## Refresh deadlines and shared drawable copies

[Per-second results](ios-idle-309d906.csv) compare 309d906 with the
485f87b probes against the same instrumentation with both optimizations.
Each 80 s run used the local Phigros 4.2.0 build 5, 24C69, a fresh copy
of the same home, 光 HD Lv.7, no note input, and a 1280 × 720 D3D12 window
on the Arc 130T. Checkpoints used the menu state and captured a selection
and one live chart image. Ranges follow chart entry, not exact audio time.
GPU and wake timing covered every interval. The CSV contains one-second
means except for counts, maxima, interval bounds, FPS and engine busy %.

| Metric | Before | After |
|---|---:|---:|
| Frame range | 750–3259 | 868–5529 |
| Intervals and recorded paints | 2510 | 4662 |
| Submission FPS | 31.38 | 58.27 |
| One-second FPS min / median | 29.0 / 30.5 | 54.1 / 58.1 |
| Interval P50 / P95 / P99 (ms) | 32.96 / 37.22 / 45.71 | 16.88 / 19.72 / 24.56 |
| Worst interval (ms) | 61.16 | 35.98 |
| Over 1000/60 ms | 2468 | 2634 |
| Over 20 / 25 / 1000/30 ms | 2293 / 2252 / 1081 | 183 / 45 / 10 |
| Mean guest execution (ms) | 12.95 | 10.78 |
| Mean requested / late wait (ms) | 7.712 / 2.786 | 0.035 / 0.029 |
| Mean host Metal (ms) | 6.014 | 4.714 |
| Mean host scanout (ms) | 1.405 | 0.001 |
| Mean measured Vulkan spans (ms) | 1.765 | 1.641 |
| WDDM 3D busy / peak one-second busy | 14.53% / 17.99% | 24.14% / 27.78% |
| WDDM 3D busy ms per frame | 4.630 | 4.143 |

A full-rate application link now retains one pending pulse when the timer
callback crosses a refresh boundary. Slow links and UIKit's internal scroll
integrator keep their previous pacing. Layer drawables use the existing
shared copy path even when presentation follows a separate command buffer.
The initial GPU spans were 1.624 ms rendering and 0.141 ms copying. A
single measured span now covers both. The main saving is avoiding another
submit and wait. The profiler includes the combined cost in DrawResident.

All 45 remaining intervals above 25 ms had zero recorded scheduler wait.
They averaged 20.03 ms guest execution, 8.33 ms host Metal, and 1.80 ms
measured Vulkan time. The earlier 48.98 FPS run predates these probes.
Run-to-run CPU and power-state variation and extra instrumentation limit
attribution. The two changes were measured together. This test does not
establish physical display cadence or a sustained 60 FPS floor.

## Worker and GPU tail check

The [third 80 s window](ios-worker-b9d3f29.csv) used the same chart and
navigation. It also batched host frame diagnostics in an 8 KiB buffer.
iNTWorker records QueryThreadCycleTime, measured time in buffered worker
writes since the previous boundary, and the logical processor at submission.
The analyzer differences only adjacent cycle readings. Cycles are not
instructions or wall time. Processor snapshots can miss migrations. The
write metric excludes formatting, independent GPU and paint logs, and
direct writes on overflow. Profiling is opt-in.

Frames 777 through 5417 produced 4641 submissions and D3D12 paints,
58.00 FPS, 16.88 / 20.20 / 25.93 ms P50 / P95 / P99 and a 60.22 ms maximum.
2632 intervals exceeded 1000/60 ms. The 61 over 25 ms averaged 0.009 ms
scheduler wait, 15.47 ms guest execution and 11.11 ms host Metal. The
measured Vulkan span averaged 5.49 ms in that group versus 1.76 ms overall.
38 of 61 had a GPU span above 4 ms, compared with 2 of 45 in the earlier
optimized run. The GPU tail varied considerably between runs.

Worker writes averaged 0.030 ms overall and 0.028 ms on the 61 long
intervals. In that group 43 of 61 submissions changed logical processor
from the prior boundary, versus 2996 of 4390 at or below 20 ms. The
corresponding median cycle counts were 61.77 and 46.93 million.
Neither log writes nor these processor samples explain the full tail.
No affinity, priority or machine power settings were changed. The next
diagnostic should separate queue residence and execution using adapter
scheduling events around the GPU outliers. The existing timestamp spans
alone cannot identify which shader or competing workload delayed a frame.

## Uncapped application throughput

Add `--guest-env IUWP_UNCAPPED=1` to the usual UIKit application launch
before the executable. The IPA runner accepts the same option. Use the
default when measuring paced playback. A full-rate application display
link can schedule its next callback on the following run-loop turn.
The clock keeps real media time and nominal display duration. Explicit
rates below the nominal refresh rate, system scrolls, suspension and
pause checks remain in effect. This option can increase power use. It
does not change the physical display or override a game's own limiter.

[Uncapped samples](ios-uncapped-a6de08d.csv) use the same Phigros 光 HD 7
profile and Windows host with a 60 Hz display. Every sample covers 80 s
of actual chart playback without gameplay input. Each starts from a
private copy of the same app home. Gameplay was verified in the test
window. The timer is uncapped in both 720p runs, so their difference
measures the new draw path together with run-to-run variation.

| 1280 × 720 | a · 302a16f | b · optimized |
|---|---:|---:|
| Frame range | 833–4730 | 881–5267 |
| Submissions and observed paints | 3898 | 4387 |
| Mean submission FPS | 48.73 | 54.83 |
| One-second median / peak FPS | 51.98 / 58.0 | 58.99 / 66.0 |
| Best ten consecutive seconds, FPS | 54.1 | 61.1 |
| Frame P50 / P95 / P99 (ms) | 18.64 / 32.87 / 40.72 | 16.71 / 28.11 / 37.38 |
| Over 1000/30 ms | 179 | 96 |
| Guest execution mean (ms) | 12.45 | 10.63 |
| Median worker cycles (million) | 51.57 | 45.75 |
| Host Metal mean (ms) | 6.24 | 5.91 |
| Vulkan span median / mean (ms) | 1.73 / 2.77 | 1.55 / 2.60 |
| 3D engine busy % | 25.09 | 29.70 |

The shared Metal encoder records active bindings and reserves only the
deferred buffer slots in use. Adjacent draws can share one encoder if
their binding indices and attachment state agree and no new clear is
required. Pixel readback and resident rendering use the same grouping.
The measurement includes GPU timestamps and CPU sampling. The optimized
run still had 390 intervals above 25 ms, averaging 7.00 ms of GPU spans
and 16.64 ms of guest execution. Neither 720p run recorded scheduler waits.
The earlier paced samples around 58 FPS were taken separately and had
shorter mean Vulkan spans. This comparison does not prove uncapping alone
raises average FPS. A submitted or painted frame need not reach scanout.

The separate variant 360 sets `--display 360x640` for a 640 x 360
landscape drawable with the same uncapped option and optimized build.
This trades image detail for throughput. Frames 898 through 5932 produced
5035 submissions and paints, averaging 62.94 FPS. One-second rates peaked
at 69.1 FPS and the best ten-second window averaged 67.0 FPS. 67 of 80
one-second samples reached 60 FPS using elapsed durations. P50/P95/P99
intervals were 15.52/19.26/26.95 ms. There were 13 intervals over 1000/30
ms, including two over 50 ms. The longest was 70.48 ms. Mean Vulkan span
fell to 0.62 ms while guest execution still averaged 10.37 ms. WDDM 3D
busy time averaged 18.06%. All three samples retained the existing Unity
JobTempAlloc shutdown warning. No physical display or system power settings changed.

## Pipelined application drawables at native resolution

Use `--display 1200x1920 --guest-env IUWP_UNCAPPED=1 --guest-env IUWP_PIPELINED=1`
for the landscape game in a window. The first option sets the portrait boot
size. Check the last two fields of iNTFrame after rotation. The second
allows full-rate display links to run without a software cap. The third
opts into one outstanding shared drawable per application client. Leave
it unset for synchronous submission. The system GPU worker and readback
path retain their existing behavior.

The producer copies the last pass payload and retains the client and slot.
The desktop waits for completion before composition and discards failed
draws. Polling and waiting use the command buffer's ticket. Queued completion
handlers run on a serial dispatch queue. Resource releases take effect
immediately for the guest. The host can postpone up to 32 physical frees
until the next bridge access. Every subsequent buffer update, redraw or
readback observes the previous work in order. The host falls back to a
synchronous draw if there is no reusable slot or the ticket table is full.

With frame profiling enabled, iNTGpuBegin and iNTGpuEnd delimit the worker's
hardware spans. iNTQueued associates its ticket with the submission even
if the worker finished later. GPU spans can overlap guest execution.
Submit-to-paint now includes any outstanding rendering for that frame.
It cannot measure input latency, physical scanout or a change in either.
To check explicit waits independently, add `--drawable-benchmark --pipelined`
to the GPU test invocation.

[Per-second counters](ios-native-070b0a0.csv) cover Phigros 4.2.0b5,
光 HD 7, with no note input for 80 seconds per run. The host used the
Intel Arc 130T on battery with a 1920 × 1200, 60 Hz panel. No power plan,
refresh rate or render scale changed. Each run used the same copied
profile, frame instrumentation, WDDM counters and uncapped display links.
The start condition was at least 140 submissions after tapping play and
30 consecutive frames with three stage-buffer calls. This aligns the
gameplay phase approximately, without locking the song clock to a frame.

The first three variants use the same letterboxed 696 × 1113 client.
Before is 070b0a0, queue is an intermediate build with synchronous
resource destruction, and after includes deferred frees. Panel repeats
after with the isolated test window set to a borderless 1920 × 1200
client after tapping play. Client size was checked at both ends. This
additional run has a different presentation workload. All measured
Metal drawables were 1920 × 1200. Each frame had a GPU span and a D3D12
paint. Each paint interval starts at the preceding paint, including the
one immediately before the measurement window. The CSV groups paints
by the frame IDs in each one-second sample. Its unprefixed interval
columns describe submissions.

| Metric | Before | Queue | After | Panel |
|---|---:|---:|---:|---:|
| Paints | 3726 | 4603 | 6735 | 6872 |
| D3D12 paints/s | 46.58 | 57.53 | 84.19 | 85.91 |
| Lowest sample paints/s | 22.99 | 19.24 | 54.01 | 77.17 |
| Samples ≥60 paints/s | 0 | 47 | 79 | 80 |
| Paint interval P95 (ms) | 37.22 | 32.93 | 15.38 | 15.39 |
| Paint interval P99 (ms) | 50.50 | 46.01 | 23.45 | 19.37 |
| Paint intervals >1000/60 ms | 3214 | 2347 | 206 | 151 |
| Paint intervals >1000/30 ms | 287 | 223 | 6 | 4 |
| WDDM 3D busy (%) | 38.46 | 48.52 | 51.51 | 45.63 |
| Mean Metal trap time (ms) | 9.10 | 5.23 | 0.85 | 0.85 |
| Mean Vulkan span (ms) | 5.64 | 6.17 | 4.02 | 3.92 |

Mean release time fell from 3.921 ms in queue to 0.003 ms in after.
These are single runs on battery. CPU and GPU clocks were uncontrolled.
The panel run still missed individual frame budgets. Its four longest
paint intervals ended at frames 1256, 2868, 4979 and 7770. Frame 2868
had an 81.51 ms paint interval, a 74.98 ms submit-to-paint delay and
a 3.21 ms Vulkan span. Identifying the source of that delay requires
timing the worker and desktop waits separately. Throughput above 60
cannot imply more than 60 physical refreshes per second on this panel.

## AArch64 execution and memory on the x64 host

[Phigros run data](ios-phigros-arm64-6f51112.csv) compares the 6f51112
host with a larger busy-mode TLB, folded page-node indices and direct
A64 branches between identity-mapped code pages. Host SHA-256 prefixes
were AD696E11070DF20D (baseline), EA3F1404EDAE882E (memory only) and
4674CAE0F12A50D8 (combined). The memory-only run was exploratory and
excluded from the paired comparison. The combined result does not
isolate the contribution of any one change.

On Intel Arc 130T, run Phigros 4.2.0 build 5 with the same 24C69 sysroot,
GPU bridge and UIKit runtime, a fresh copy of the same home, network off,
a 1920 × 1200 drawable and a 1920 × 1175 client on a private desktop.
Use host frame profiling, uncapped links, pipelining, compressed texture
compatibility and automatic pass grouping. Wait for 45, 35, 48 and 30
consecutive frames with 3, 39, 5 and 3 stage-buffer commands, respectively.
Allow three seconds to settle in each menu and four in the chart. Measure
each menu for four seconds and 光 HD 7 for 30 seconds without note input.

Compare baseline, combined, combined, baseline in that order. Pool unique
paint intervals by scene, including the preceding paint at each start.
Compute FPS as total paints divided by total elapsed seconds. Use nearest
rank for paint interval percentiles. Execution and refill columns are
per-frame medians from submission counters. All sampled paints were
D3D12 with no pixel-returning draw or readback commands. The chapter
used GPU copies. Other measured windows used direct signals. Transition
frames are excluded. Two runs per host do not control for thermals,
background activity, display scanout or player input.

## Automatic pass grouping on application queues

On Windows x64 with Intel Arc 130T and iOS 24C69, launch Phigros 4.2.0
build 5 from a test library with networking off, an adaptive window and
the default pipelined Metal bridge. Enable host frame profiling. Stay at
the title without tapping, wait 30 seconds after the first nonuniform
image and compare the last 12 seconds of unique D3D12 paints. This route
uses an 844 × 390 drawable and a 1055 × 488 client. Leave uncapped display
links and compressed texture compatibility off.

| Queue configuration | Paints | Paints/s | P95 interval (ms) | Mean resident draw calls combined per frame (ms) |
|---|---:|---:|---:|---:|
| Previous default at adc8806 | 280 | 23.35 | 57.64 | 19.89 |
| Forced grouping at adc8806 | 607 | 50.61 | 25.31 | 0.53 |
| Automatic grouping | 596 | 49.61 | 24.84 | 0.56 |

Each row is one trial. All sampled frames used direct signals with zero
pixel readbacks. The last column sums op 12 bridge wall time for each
frame before averaging. Some GPU work finishes later on the worker.
Use the same scene and dimensions when comparing results. The uncapped
chart runs below exercise a different workload.

## Native-resolution menu and transition measurements

[Stage results](ios-menu-df36bdb.csv) cover Phigros 4.2.0b5 on iOS 24C69.
All variants use the Intel Arc 130T, AC power, an isolated desktop, the same
copied profile, network off, host frame profiling, `--display 1200x1920`,
`--guest-env IUWP_UNCAPPED=1` and `--guest-env IUWP_PIPELINED=1`.
The landscape drawable was 1920 × 1200 throughout each measured interval.

The historical runs below opted into both switches. Current pipelined
application queues enable pass grouping when the bridge accepts an empty
group drain. Use `--guest-env IUWP_BATCH_PASSES=0` to compare immediate
passes or `=1` to explicitly request grouping. System GPU queues and
non-pipelined applications still require opt-in. Compressed texture
compatibility and uncapped display links remain separate opt-ins.

Rebuild both the Metal plug-in
and Vulkan bridge before using them. A pass group also needs the updated
window host to keep intermediate writes out of the presentation path.

- `--guest-env IUWP_COMPRESSED_TEXTURES=1` enables the compatibility
  profile used for family-based texture selection. It reports Apple1 and
  Apple2 and their initial iOS feature sets. This is a partial compatibility
  profile and does not implement every feature of those GPU families.
  The shared guest layout handles 2D ASTC LDR and PVRTC1 blocks, including
  the sRGB variants. It keeps PVRTC mip transfers whole, disallows render
  targets and compressed mip generation, and rejects unsupported formats
  such as ASTC HDR. The Windows bridge decodes to BGRA on first sample
  and retains the sampled texture until invalidated. Vulkan handles sRGB.
- `--guest-env IUWP_BATCH_PASSES=1` records ordered intermediate resident
  passes into the same Vulkan command buffer. Bit 31 in the resident flags
  requests continuation. Passing that flag with no target or bytes drains
  the group. A terminal pass, readback, resource release, update of a bound
  buffer, 32 passes or 16 MiB of group payload forces a boundary.
  A final queued drawable includes the copy in its submission. IOSurface
  writes still complete synchronously. DrawResident counts are bridge calls.
  Multiple calls can contribute to one GPU timestamp span.

### Procedure

Tap the title, the chapter and the play control in order. Use the last
35 completed submission IDs at each tap for the corresponding menu.
Use the rest of the route between those windows for transition outliers.
Each chart window covers 18 seconds of 光 HD 7 with no note input.
The profiler records D3D12 paint completion separately from Metal
submission. Paint FPS uses elapsed time between paints including the
preceding paint when present. This measures host throughput, not scanout.
The first stable signature column measures time from the last frame at a
tap to the first of 45 frames with 39 stage-buffer commands, 48 with five,
or 30 with three respectively. These are workload markers, not timing
of user-visible controls. The frame with the longest submission interval
has separate execution, other trap and Metal columns. The warnings column
counts Unity texture decompression messages over the entire run.

The first series used a 696 × 1113 client with letterboxing and a three
second dwell after recognizing chapters or selection. Control used the
df36bdb Metal plug-in with the new decoder inactive. Codec enabled host
texture decoding alone. Group added the initial pass grouping. Menus
added stage-buffer dependency checks and tracked BGRA dimensions through
multiple drawable writes. The second series ran with a 1920 × 1200 client
and five second dwell, testing the final plug-in first (fullnew) and
the df36bdb plug-in second (fullold) on the same updated host and DLL.
Clocks and thermal state were uncontrolled. Each row is a single sample.

### Results in the 1920 × 1200 client

| Window | Control paints/s | Both changes paints/s | Control P95 ms | Both P95 ms | Mean Metal ms before → after |
|---|---:|---:|---:|---:|---:|
| Title | 29.98 | 55.23 | 37.05 | 24.23 | 16.20 → 1.18 |
| Chapters | 14.55 | 17.32 | 73.74 | 61.35 | 13.48 → 2.34 |
| Song selection | 24.18 | 32.71 | 43.47 | 49.45 | 20.14 → 3.01 |
| Chart | 90.97 | 88.27 | 13.52 | 14.36 | 0.68 → 0.78 |

| Transition | Time to signature in seconds before → after | Longest paint gap in seconds before → after | Submissions over 100 ms before → after |
|---|---:|---:|---:|
| Title to chapters | 10.15 → 7.75 | 8.74 → 6.35 | 23 → 6 |
| Chapters to selection | 11.45 → 5.56 | 2.13 → 1.38 | 15 → 5 |
| Selection to chart | 8.78 → 8.24 | 3.08 → 2.30 | 3 → 3 |

Unity decompression warnings fell from 370 to zero. Chapters still
averaged 50.00 ms of guest execution per frame. The longest submission
interval entering chapters included 3064 ms of emulated CPU execution,
3087 ms of other traps and 21 ms of Metal calls. Attribute the other
traps separately before choosing a filesystem or IPC optimization.

Stable 60 FPS in menus remains unmet. Song selection throughput rose
but its P95 paint gap increased. In the letterboxed series title and
selection improved from 25.91 and 24.35 to 51.80 and 36.84 paints/s,
while chapters fell from 14.70 to 13.79. Chart throughput fell from
84.46 to 73.65 in that series and by 3% in the full-size pair.
These samples cannot isolate the effect of power or clock variation.
Leave both switches opt-in while investigating the regressions.

## Phigros readback versus shared textures on 2026-12-27

[Per-run counters](ios-phigros-scanout-2ba20eb.csv) cover the installed iOS
Phigros 4.2.0 build 5 on 24C69 and Intel Arc 130T. Four offline runs used
fresh copies of the same profile on a private Windows desktop. The order
was readback-2, shared-2, shared-3, readback-3. The suffix identifies the
pair. Initial launches with a reduced sysroot reported NullGfxDevice and
produced no usable frames. All four measured runs used the same sysroot
with Metal.framework.

The baseline isolates the compatibility path in the same host. In a separate
copy of the bridge at 2ba20eb, rename only the optional exported function
wsm_reims_scanout_v1 in shared.rs and build in release mode. Point WSM_REIMS_DLL
at that DLL for Vulkan readback and D2D, and at the regular DLL for shared
textures and D3D12. This also changes queued draw handling. The difference
includes synchronization, queuing and desktop rendering together. SHA-256
prefixes were 1F80F0C5974429D9 (host), B4D0B082539CA091 (Metal plug-in),
AADC534E92071311 (readback) and D9609FE1D1C2BBCE (shared).

Use the uncapped, pipelined, compressed texture and batch pass switches
above with IUWP_PROFILE_FRAMES=1. Both modes used a 1920 × 1200 drawable
and 1920 × 1175 client. Follow the same route to 光 HD Lv.7. Detect title,
chapters, selection and chart by 45, 35, 48 and 30 consecutive frames with
3, 39, 5 and 3 stage-buffer calls respectively. Wait three seconds in each
menu and four on the chart, then sample four seconds per menu and 30 seconds
of chart playback without note input. Readback mode also captured reference
screenshots one second before sampling. Exclude loading and transitions
from timing and check them separately for readback.

Count each submission ID once at its first successful iNTPaint. Include
the preceding paint for the first interval of each window. Pool intervals
by scene across the two runs per mode and use nearest-rank percentiles.
Guest FPS uses iNTFrame timestamps. Paint FPS measures host window throughput.
Physical refresh, input latency, clocks and background load were uncontrolled.

### Pooled window results

| Scene | D2D FPS | D3D12 FPS | D2D P95 ms | D3D12 P95 ms | D2D P99 ms | D3D12 P99 ms |
|---|---:|---:|---:|---:|---:|---:|
| Title | 23.62 | 36.80 | 73.15 | 47.58 | 94.47 | 136.25 |
| Chapters | 11.17 | 14.40 | 134.67 | 114.14 | 176.96 | 142.77 |
| Selection | 21.95 | 33.81 | 69.75 | 47.96 | 88.59 | 61.12 |
| Chart | 42.90 | 75.46 | 34.31 | 18.80 | 44.45 | 25.78 |

Chart throughput increased 75.9%. Median paint spacing fell from 21.75 to
13.11 ms. Intervals exceeding 1/30 s fell from 146 of 2,576 to 12 of 4,531.
There were still 534 intervals over 1/60 s and the worst gap was 72.07 ms.
The two readback runs varied from 37.33 to 48.47 FPS, while shared runs
reached 74.30 and 76.62 FPS. This is a small sample of one song. Menu
windows were short and title P99 worsened despite higher pooled throughput.

### Path verification

For every submission in the four measured scenes on shared textures, the
profiler recorded a scanout call (op 0), a queue ticket and no ReadAspect
(op 7) or pixel-returning Draw (op 4). All observed paints in those windows
used D3D12. This includes all 4,531 chart frames. In the baseline each
sampled frame read 9,216,000 bytes and paints used D2D. These counters
measure CPU pixel readback at the bridge. D3D12 still copies the shared
resource into the DXGI back buffer on the GPU.

Across both full shared sessions there were 8,451 Metal submissions and
8,445 unique successful paint IDs, including 8,443 D3D12 and two D2D.
The two D2D frames occurred between selection and chart (shared-2 ID 1500
and shared-3 ID 1770). Each included one full-size read and write, with
no scanout attempt or queued ticket. The preceding and following paints
used D3D12. The trace does not identify the caller of the read or explain
the entire transition delay. No other ReadAspect or pixel-returning Draw
was recorded in either shared session.

## D3D12 shared resource and fence experiment on 2026-12-28

Build the bridge with `./wsm/scripts/build-vgpu.ps1` and the host with
`./iNT/build.ps1`. The bridge build applies two patches to pinned dependency
checkouts and verifies the resulting Git blob hashes. Point WSM_REIMS_DLL
at the release bridge and enable guest IUWP_PIPELINED=1 for queued draws.

On supported Windows adapters the host creates committed BGRA8 D3D12
resources and a shared fence per slot. The Vulkan runtime imports each
resource and its fence as a timeline semaphore. Final passes that discard
or clear the previous contents render into the imported image. A subsequent
guest write detaches the private backing and LOAD restores the published
pixels first. A retained guest reference prevents pool reuse. Frames that
require prior contents can still use the combined render and copy path.

After Vulkan schedules the render, a signal follows on the same locked
queue. The window can queue its D3D12 wait once that submission succeeds.
DXGI uses three back buffers. The source lease stays live until the D3D12
copy fence retires. The worker still waits for GPU completion to deliver
Metal status, and subsequent bridge accesses can block on the worker.
D3D12 still copies into the DXGI back buffer. D3D11 remains available for
adapter selection, composition and compatibility with older bridges.

### Phigros results

[Per-run counters](ios-phigros-d3d12-direct.csv) follow the preceding
Phigros protocol on the same Intel Arc 130T, profile and 1920 × 1200
drawable. Order was direct-4, shared-4, shared-5, direct-5. Both paths
used the updated x64 host (SHA-256 prefix CB0654DA76D67430) and three
DXGI buffers. The control DLL D9609FE1D1C2BBCE used D3D11 shared textures
and a combined Vulkan render and copy. The experimental DLL 0B6ADFDA59B22A19
used D3D12 resource import and GPU waits. The final build adds capability
and failed-command checks to the experimental build. This comparison
isolates the bridge paths with triple buffering held constant.

| Chart metric | Previous shared path | Direct |
|---|---:|---:|
| Unique window paints | 4,392 | 4,372 |
| Paint FPS | 73.16 | 72.85 |
| Median paint interval (ms) | 13.61 | 13.50 |
| P95 interval (ms) | 18.61 | 16.43 |
| P99 interval (ms) | 24.14 | 20.64 |
| Intervals over 1/60 s | 531 (12.09%) | 188 (4.30%) |
| Median submission to EndPaint (ms) | 7.11 | 1.45 |

Mean throughput was essentially flat with opposite changes in the two
pairs. Long paint intervals were less frequent in both direct runs.
EndPaint may now precede GPU completion. The timing change measures host
waiting and does not establish physical display or input latency.

Join iNTQueued tokens to iNTGpuSignal to distinguish direct and copied
submissions. All 4,372 experimental chart frames recorded direct signals,
D3D12 paints and zero ReadAspect or pixel-returning Draw calls. All 123
experimental chapter frames used the copied path. Each full run had one
readback and D2D paint during the selection-to-chart transition, including
IDs 1705 and 1666 in the direct runs. This test covers one song without
note input. It does not establish frame pacing across games or drivers.

A separate verification run (final-6, excluded from the pooled comparison)
used the standard x64 build 867A277B23EEB301 and final DLL A0EF8FE0D56E40AA.
All 2,088 chart paints used direct rendering and D3D12 without readback.
This run reached 69.57 paints/s with P95 17.06 ms. Frame 1677 during the
transition still used D2D and one readback.
