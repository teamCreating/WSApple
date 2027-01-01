# JIT 2 · Additional native body producers

The [directory unit probe](directory.md) and [iDroid Lite system comparison](lite.md)
measure the later lookup change. Full-service testing is on hold.
The historical trials on this page predate that change.

Measured locally on 2027-01-01 (UTC+08:00) from npu 5a63030 and 28dfcae.
One full-service cold boot per arm, B then A, with a separate test-only probe.
Both runs loaded SpringBoard, reached 144 simultaneous host processes and
timed out at the 180-second budget without a captured panel. No time to
first frame, usable home screen or interaction result was established.

| Metric | A | B |
|---|---:|---:|
| Recorded launches | 235 | 275 |
| 64th launch (s) | 18.021 | 18.865 |
| 128th launch (s) | 38.86 | 37.568 |
| 192nd launch (s) | 107.913 | 79.192 |
| 256th launch (s) | Unreached | 145.214 |
| Engines observed | 447 | 522 |
| Inserted blocks | 29785901 | 34189869 |
| Generated code (MiB) | 11258.3 | 12915.65 |
| Region rotations | 1199 | 1370 |
| Full flush count at last insertion | 0 | 0 |
| Repeated sites in one engine (%) | 27.602 | 27.188 |
| Native copies | 1028897 | 2703587 |
| Native copies per inserted block (%) | 3.454 | 7.908 |
| Aggregate translation elapsed (s) | 397.614 | 545.651 |
| Elapsed per inserted block (ns) | 13349.05 | 15959.43 |
| Estimated process CPU (s) | 1316.031 | 1414.734 |
| Estimated process cycles (billions) | 4847.713 | 5208.563 |
| P-core share of sampled insertions (%) | 37.49 | 36.686 |
| Estimated other CPU (%) | 22.135 | 23.825 |
| Minimum commit headroom (MiB) | 251 | 332 |
| Minimum available RAM (MiB) | 1937 | 1204 |
| Minimum C drive free (MiB) | 61568 | 61061 |

Both arms used the same executable with launchd publication enabled. B also set IUWP_BOOT_NATIVE_PRODUCERS to 1. The two extra 6 MiB sections received writes from the early service and proxy paths. Their consumers recorded 256,624 and 1,256,371 hits respectively, included in the total.

The observed hit rate grew by 4.454 percentage points. The 192nd launch was earlier in B, but B also created 40 more processes over the full interval. It did more translation work. Among 203 completed proxy pairs across 174 targets, reuse rose from 9.267% to 13.096%. Their median per-engine elapsed translation time per block increased from 8,116 to 8,500 ns. Matched non-proxy coverage grew from 3.494% to 7.841%. The extra producers expanded coverage without demonstrating a consistent time saving.

Both runs were under memory pressure. Core placement and background work varied.
The figures are observations from one pair. Keep the experiment isolated.

See [the full counters](boots.csv), [the matched subset](matched.csv)
and [test setup, definitions and limitations](../../tests/jit_ab/README.md).

## Separate GPU panel trial

Ran A then B on an Intel Arc 130T. The supplemental profile used 192 slots,
a 300 s host budget, a guest clock divisor of three and a headless GPU panel.
Each stopped iDroid system volume was cloned from the same seed, rebinding
9,357 live ownership records. Both generated the same service-policy digest.
This is a separate, reduced-service profile. Do not compare its totals
directly with the full cold-boot run above.

| Metric | A | B |
|---|---:|---:|
| First panel BMP creation (s) | 252.029 | 256.539 |
| Maximum captured RGB channel | 2 | 1 |
| Recorded launches | 246 | 257 |
| 192nd launch (s) | 173.488 | 190.102 |
| Inserted blocks | 59766926 | 60150787 |
| Generated code (MiB) | 22064.63 | 22198.69 |
| Region rotations | 3043 | 3065 |
| Native copies | 137308 | 3643941 |
| Native copy rate (%) | 0.23 | 6.058 |
| Aggregate translation elapsed (s) | 600.699 | 601.231 |
| Sampled host CPU (s) | 2647.578 | 2622.812 |
| Estimated other CPU (%) | 16.29 | 16.049 |
| P-core share of retained site events (%) | 33.574 | 37.81 |
| Site events beyond sample limit | 16318 | 15356 |
| Minimum commit headroom (MiB) | 298 | 226 |
| Minimum C drive free (MiB) | 57505 | 56344 |
| Copies from first additional section | 0 | 1114144 |
| Copies from second additional section | 0 | 2389265 |

The two new publishers raised reuse from 0.230% to 6.058%, but the first panel file appeared 4.5 s later and both captures were nearly black (maximum RGB component 2 and 1). Even among the 195 matched proxy transfers, higher reuse coincided with a higher median elapsed time per block. P-core share also differed by 4.2 percentage points. The data support broader reuse without establishing any startup speedup.

Where present, the first BMP matched a sequence-one panel record and the
worker log for the corresponding backboardd PID and image version. File
creation times start at the opening of the host stderr log. The metrics
collector does not verify the trace identity chain. These captures cannot
establish home-screen readiness, window paint or interactivity. Both sessions
ended at their time limit. Only one run was made per arm. Per-engine limits
truncate the site sample in this trial. Total block and byte counts remain
independent of sampling. See [GPU observations](gpu.csv) and
[matched workers](gpu-matched.csv).

To repeat this supplemental pair, use a stopped, compatible test-only
iDroid volume on the same drive as the output and an empty short path for
$gpuRuns. Supply the existing GPU bridge in $bridge. Keep the source volume
offline during cloning. The script never boots the original volume.

```powershell
& $python -B -u "$tools/run.py" --build $bin --tree $base --output $gpuRuns --sysroot $sysroot --profile idroid --seed $seed --gpu $bridge --divisor 3 --slots 192 --seconds 300 2a 2b
& $python -B "$tools/report.py" "$gpuRuns/2a" "$gpuRuns/2b" > "$gpuRuns/gpu.csv"
& $python -B "$tools/matched.py" "$gpuRuns/2a" "$gpuRuns/2b" > "$gpuRuns/gpu-matched.csv"
```
