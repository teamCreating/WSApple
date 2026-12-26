# Windows x64 iOS startup measurements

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
