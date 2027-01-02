# x64 ARM64 execution experiments

Run the correctness checks from the repository root in PowerShell 7 with the iNT build environment installed. The default command builds two isolated archives and runs only synthetic instructions. It needs two available logical CPUs. No app, firmware or system services are used.

```powershell
./iNT/tools/experiments/p2/run.ps1
./iNT/tools/experiments/p2/run.ps1 -Cores 2,6 -Groups 12
```

Choose two available logical CPU indices for the optional comparison. Use a distinct `-Output` directory to keep repeated runs. Archives, executables and CSV files default to `iNT/build/p2`. The production archive keeps its current behavior.

## Direct edges

The candidate preloads the first eligible 64-bit GPR into RBX before the block poll. A direct edge can skip that load if the immediately preceding host store wrote RBX back to the same guest GPR. The stored value stays visible to exceptions and callbacks. Label boundaries discard the outgoing match. The slow poll reloads after calling the handler. Indirect entry and resumed execution use the ordinary block address. Native body replay and publishing are excluded.

The probe asserts successful links as well as register values. Tests exercise wraparound, mismatched inputs, W-register zero extension, conditional exits, stop/resume, callback mutation, code replacement and register selection. The link count reports installed edges, not dynamic execution frequency.

## Two workers

Two warmed Unicorn engines execute on separate Windows threads. Each worker owns its registers, JIT and private writable pages. Both use the same guest addresses. Serial and parallel runs use the same workers, CPU assignments, inputs and result checks. Outside measurement, both map one host page and exchange values for 128 rounds per workload. Each writer owns a separate slot. Windows events separate the stores and loads. This tests phased visibility only.

The live iOS scheduler still owns one CPU and switches saved contexts. Concurrent access to its mutable mappings, Mach rights, thread state, exclusive monitors and executable invalidation requires separate coordination. Do not infer application thread safety from the mailbox check.

## Measurement

Each 16-block chain uses either one ADD per block or a dependent ADD/EOR/SUB/EOR sequence. Both include a conditional loop exit. The script alternates the order of serial and parallel work, discards one warmup pair and takes medians of four pairs per process. It randomly interleaves baseline-only A/A controls and A/B comparisons, balancing process order within each group (ABBA or BAAB). Report the median of paired percentage reductions and the 90th percentile of absolute A/A differences. Treat that percentile as a local variability estimate. It is not a confidence interval.

Serial thread cycles cover both execution loops. Wall time also covers worker handoffs and a final private guest store. The two-worker ratio compares serial and parallel wall time **within** one build. It does not measure the benefit of the register patch.

## Local results against 5e7345a

Two 12-group runs per CPU pair. The second run also included the shared-page check in the untimed test suite. Each cell below summarizes 24 balanced groups. Positive reductions mean fewer cycles.

| Kernel | Logical CPUs | Serial cycle reduction | A/A absolute P90 | Faster groups | Baseline two-worker ratio | Candidate two-worker ratio |
|---|---|---:|---:|---:|---:|---:|
| ADD | 2, 6 | −1.56% | 5.53% | 4/24 | 1.92× | 1.92× |
| ADD | 4, 8 | −0.82% | 5.51% | 9/24 | 1.94× | 1.91× |
| Mixed | 2, 6 | 7.69% | 5.22% | 24/24 | 1.87× | 1.92× |
| Mixed | 4, 8 | 6.43% | 5.09% | 23/24 | 1.91× | 1.90× |

The mixed chains consistently consumed fewer cycles. The short chains generally moved in the opposite direction, within local A/A variation. The mixed serial wall time reductions (6.39% and 7.01%) were also within A/A variation (8.97% and 7.69%). Keep the patch experimental until broader dependency patterns and real edge coverage justify changing the default.

## Shared page and execution boundaries

The shared test maps the same 4 KiB host allocation into two engines. A reader lock keeps the code image stable while a slice runs. Only a small set of register operations and local direct branches can bypass the memory lock. Each change of stop PC retires translations on the fixture's single code page. Without this step a previously translated block at the new stop PC could run past the checked range. Code updates take the writer lock and invalidate both engines.

All other slices run under one memory lock. Guest stores advance a page generation. An engine clears stale exclusive state before its next locked slice, including when a peer restored the original value. This deliberately permits false retries across unrelated addresses. The fixture uses known terminating programs and no external writers. It does not cover live mappings, arbitrary guest control flow, callbacks that mutate memory, IPC or scheduler preemption.

The untimed checks cover 256 contested updates per width (32 and 64 bits), restored values, CLREX, unmapped reads, concurrent reader progress while code publication is excluded, and 32 alternating code images. To repeat only the shared measurements after building, run the following from the repository root.

```powershell
./iNT/.venv/Scripts/python.exe ./iNT/tools/experiments/p2/compare.py ./iNT/build/p2 --shared-only --cores 2 6 --groups 12
```

Each pair compares forced serialization with gated execution in the same binary. Both workers run an ADD/SUBS/branch loop followed by a serialized shared load. Sparse samples run 3,000,000 iterations once. Frequent samples sum 64 intervals of 10,000 iterations. Timings include worker dispatch, translation retirement, retranslation and shared access. Register setup and verification are outside the timed interval. Each group randomly orders A/A and A/B processes. Each process alternates order for eight pairs, discards the first two and takes the median paired wall time reduction. A/A uses serialization on both sides.

| Archive | CPUs | Sparse reduction | Sparse A/A absolute P90 | Frequent reduction | Frequent A/A absolute P90 |
|---|---|---:|---:|---:|---:|
| Baseline | 2, 6 | 49.22% | 6.74% | 46.69% | 13.37% |
| Forwarding | 2, 6 | 48.67% | 4.50% | 49.29% | 12.70% |
| Baseline | 4, 8 | 45.78% | 3.82% | 42.63% | 15.60% |
| Forwarding | 4, 8 | 48.63% | 5.46% | 47.19% | 13.39% |

All 12 groups per cell favored gated execution. Both workloads are compute-heavy. The controls show substantial variation with frequent boundaries, and the experiment does not establish an incremental gain from forwarding or predict game FPS.
