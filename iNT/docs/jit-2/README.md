# JIT 2 · Additional native body producers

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
