# Metal and guest CPU frame inspector

Set `IUWP_PROFILE_FRAMES=1` on the Windows host running an iOS Metal workload
with Unicorn. Redirect that host's stderr to a file. The variable is opt-in
and ordinary startup benchmarks clear it. No guest modification or full
syscall trace is required. Use one app run per log. Keep diagnostic logs
local because the app can write private content to stderr.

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
  entry to a Metal submission. Frame N measures N−1 to N, including any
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
