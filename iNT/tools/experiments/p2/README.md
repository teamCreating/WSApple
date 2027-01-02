# x64 ARM64 execution experiments

Run the correctness checks from the repository root in PowerShell 7 with the iNT build environment installed. The default command builds two isolated archives and runs only synthetic instructions. It needs two available logical CPUs. No app, firmware or system services are used.

```powershell
./iNT/tools/experiments/p2/run.ps1
./iNT/tools/experiments/p2/run.ps1 -Cores 2,6 -Groups 12
```

Choose two available logical CPU indices for the optional comparison. Use a distinct `-Output` directory to keep repeated runs. Archives, executables and CSV files default to `iNT/build/p2`. The production x64 archive now enables register forwarding. The baseline explicitly disables it.

## Direct edges

The candidate preloads the first eligible 64-bit GPR into RBX before the block poll. A direct edge can skip that load if the immediately preceding host store wrote RBX back to the same guest GPR. The stored value stays visible to exceptions and callbacks. Label boundaries discard the outgoing match. The slow poll reloads after calling the handler. Indirect entry and resumed execution use the ordinary block address.

The probe asserts successful links as well as register values. Tests exercise wraparound, mismatched inputs, W-register zero extension, conditional exits, stop/resume, callback mutation, code replacement and register selection. The link count reports installed edges, not dynamic execution frequency.

## Two workers

Two warmed Unicorn engines execute on separate Windows threads. Each worker owns its registers, JIT and private writable pages. Both use the same guest addresses. Serial and parallel runs use the same workers, CPU assignments, inputs and result checks. Outside measurement, both map one host page and exchange values for 128 rounds per workload. Each writer owns a separate slot. Windows events separate the stores and loads. This tests phased visibility only.

The live iOS scheduler owns the authoritative CPU and switches saved contexts. The scheduling owner coordinates bounded parallel batches. A separate lookahead CPU receives value snapshots only. Concurrent access to its mutable mappings, Mach rights, thread state, exclusive monitors and executable invalidation requires separate coordination. Do not infer application thread safety from the mailbox check.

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

The mixed chains consistently consumed fewer cycles. The short chains generally moved in the opposite direction, within local A/A variation. The mixed serial wall time reductions (6.39% and 7.01%) were also within A/A variation (8.97% and 7.69%). These historical measurements alone did not establish a broad application speedup.

## Shared page and execution boundaries at e0a5994

This section records the original page-wide experiment. The current locking and invalidation policies are described below.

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

## Lock granularity and targeted invalidation

At 2ed3ee9 the probe kept the same one-page mapping and two private translators. While holding the code reader lock, it classifies a slice and reads the initial base register from the idle CPU. An unsigned-offset 32/64-bit LDR or STR may lead a loop only when the rest of the slice has local control flow and cannot modify the base. Single-instruction LDXR/LDAXR and STXR/STLXR are also recognized. All accesses must fit a single 64-byte stripe. The stripe size is an experimental synchronization choice.

Lock order is code, page, stripe. A known access holds the page lock shared and takes the stripe shared for reads or exclusive for writes. Register-only slices skip both memory locks. Unknown or spanning accesses take the page lock exclusively and discard exclusive state at the boundaries. This conservative fallback can force retries if an unsupported exclusive sequence is split. A store advances every touched stripe's generation, even when it restores the previous bytes. A conditional store checks its reservation under the same lock. Host copies must participate in this protocol too.

The pinned Unicorn revision checks the stop address during translation in `translate-a64.c`. Its return path in `softmmu/cpus.c` invalidates the preceding byte to retire the old exit. For a changed stop the probe removes translations overlapping the **new** four-byte stop instruction. For code publication the writer waits for all readers, updates both engines and invalidates translations overlapping the changed instruction. A generated-edge hook counts 15 interior translations on a cold 16-block chain, zero on the targeted revisit and 15 on a whole-page revisit. The count excludes the exit block.

### Initial handoff tests at 2ed3ee9

The tests exercise the CPU portion of `engines/ios/unicorn.cpp` context handoff in isolation. They use real Unicorn CPU snapshots and a test recovery callback for the synchronization check in `Engine::resume`. The production scheduler and its ready queue remain unchanged.

- Park one CPU inside a guest instruction and verify another reader or disjoint writer can finish. Probe conflicting locks directly without sleep-based assertions.
- Verify disjoint exclusive updates, same-address races, restored-value writes, spanning stores, host copies, and recovery after an unmapped read.
- Check duplicate ownership rejection, same-lane and cross-lane restores, TLS, SP, flags, SIMD state, resume PC and exclusive retry after a switch. A changed synchronization generation invokes the recovery callback.
- Alternate shortened and extended straight-line slices on both engines and replace an interior instruction. Check the resulting PC and register value.

The timing table below belongs to this earlier locking experiment.

### Granularity measurements

After building, run each CPU pair in its own comparison. Save the CSVs before repeating with the same output path.

```powershell
./iNT/.venv/Scripts/python.exe ./iNT/tools/experiments/p2/compare.py ./iNT/build/p2 --granularity-only --cores 2 6 --groups 12
```

Both arms use both workers. Readers compare page-exclusive locking against shared reads of the same address. Writers compare page-exclusive locking against stores to distinct stripes. Boundary compares whole-page retirement against targeted retirement for a 16-block loop interrupted by a separate load. Adjacent repeats the comparison for a single loop block that ends at the stop address and must already be retired by Unicorn. The A/A control uses the reference policy twice. Each row pools two runs of 12 groups using the paired method above. The second run includes additional untimed handoff and host-write checks.

| Workload | Archive | CPUs | Median wall reduction | A/A absolute P90 | Faster |
|---|---|---|---:|---:|---:|
| readers | baseline | 2, 6 | 48.26% | 5.95% | 24/24 |
| readers | baseline | 4, 8 | 48.04% | 4.91% | 24/24 |
| readers | candidate | 2, 6 | 47.34% | 5.85% | 24/24 |
| readers | candidate | 4, 8 | 48.15% | 6.85% | 24/24 |
| writers | baseline | 2, 6 | 48.41% | 6.11% | 24/24 |
| writers | baseline | 4, 8 | 49.23% | 6.67% | 24/24 |
| writers | candidate | 2, 6 | 49.99% | 7.81% | 24/24 |
| writers | candidate | 4, 8 | 46.44% | 6.52% | 24/24 |
| boundary | baseline | 2, 6 | 37.28% | 26.37% | 24/24 |
| boundary | baseline | 4, 8 | 40.73% | 25.97% | 24/24 |
| boundary | candidate | 2, 6 | 37.35% | 23.55% | 24/24 |
| boundary | candidate | 4, 8 | 39.34% | 31.32% | 24/24 |
| adjacent | baseline | 2, 6 | 3.38% | 27.39% | 15/24 |
| adjacent | baseline | 4, 8 | 1.92% | 25.49% | 15/24 |
| adjacent | candidate | 2, 6 | 4.15% | 18.60% | 16/24 |
| adjacent | candidate | 4, 8 | -1.96% | 22.00% | 11/24 |

The concurrent reader and disjoint writer reductions were well above local control variation. The chain also reduced translation work in the deterministic edge check. Timing was noisier for short dispatches. The adjacent case stayed within control variation and showed no reliable gain. These measurements do not establish a game frame rate or rank the two archives.

## Scheduler pre-integration checks

The default `run.ps1` command builds `scheduler.cpp` as a standalone C++20 test with private access enabled for that translation unit only. The test includes the iOS Unicorn engine source directly, with no application entry point or boot. The same object links separately to both experimental archives. The shared C tests still run two independent engines. These are complementary tests of the serial scheduler and the proposed parallel memory protocol.

| Area | Deterministic assertions |
|---|---|
| Ready queue and preemption | Real `Engine::countBlock` stops before the second two-instruction block of a four-instruction quantum. Check remaining process budget, PC, TLS and thread port, resume exactly once, then check 128 alternating rotations. A suspended peer leaves the live CPU in place. |
| VM lifetime | The mapping writer drains slices and host copies before mapping, protecting or removing the second view on both CPUs. Both views resolve to the same stripe generations. Check 16 cycles including a read-only fault, an unmapped fault, stale host tickets, cross-view conflicts and remap at the same address. The scheduler test also maps two guest views through `Engine::mapShared`. |
| IPC and syscall resume | Real semaphore wait/signal traps feed `Process::pollWaits`. Verify wake-before-signaller ordering, held waiters, pending arm thread state, restart PC after a synchronization change, and single consumption. Expire a waiter before polling to compare Mach status with BSD errno. An injected lock completion covers the optional second result and carry flag. |
| Exclusive progress | Check byte, halfword, word, doubleword and pair contention. Cut a paired exclusive update at every interior boundary. Force two contenders through 128 failed/successful pairs and let guest CBNZ retry. Verify exactly 256 increments and an unchanged upper half. An intentionally spinning fallback yields at a block boundary and releases the memory lock. |

The page lock protects a conservative generation snapshot when the decoder cannot identify a single reservation stripe. A later conditional or complex fragment validates the snapshot before proceeding. This preserves an uninterrupted monitor across a split while still rejecting a write that restores the same bytes. A fault, thread switch or mapping mutation discards stale state. Aliased host copies require a current mapping generation and write access.

Tests use counts, register values, PCs, queue state and memory contents as pass criteria. Finite event timeouts guard against hangs. No short wall-time delta is interpreted as a speedup. The standalone scheduler remains single-owner. The two-worker fixture models one backing object with one extra alias and explicit host copies. It does not exercise arbitrary application mappings, all host write paths or concurrent live process callbacks. The fallback budget bounds gate occupancy in the tested loops. It cannot prove fairness under arbitrary guest contention.

## x64 application lookahead

The normal `iNT/build.ps1` path enables paired loads, paired stores and direct-link register forwarding. Use `-ForwardRegisters:$false` to build a comparison host. The ARM64 host is unchanged.

The application scheduler can prepare a parked thread's counted integer loop while another thread runs. This path is on by default for translated x64 applications and eligible Lite display processes. Guest tracing, startup training, registration and PC sampling disable it. Set `IUWP_CPU_LOOKAHEAD=0` to disable it. With `IUWP_PROFILE_TRANSLATION=1` the host reports offered previews, accepted previews and instructions committed at shutdown.

The second CPU starts lazily. Its input contains values only. A candidate has at most 32 instructions on one private RX page, one decrement and one conditional back edge. It must account for at least 512 instructions in at most 128 trips. At most one fixed-address aligned scalar load or store can lead the loop. Only resident private data qualifies. The worker executes on private scratch pages and retires translations covering a changed loop. The process owner never waits for an unfinished result when dispatching.

Before publishing the result, the owner rechecks the thread, PC, code, synchronization generation, GPRs, flags, access permissions, memory value and remaining budgets. A pending syscall result, changed input or insufficient allowance leaves normal execution in control. The lookahead worker has no writable process view. The scheduler's parallel batches below have a separate shared working set.

The scheduler suite tests full and partial loops, scalar loads and stores, replaced code, modified registers and memory, revoked or shared mappings, pending results, insufficient instruction and polling budgets and explicit disablement. Tests wait for a preview only to force a deterministic commit or rejection. They do not measure live acceptance rate or frame rate.

## Parallel scheduling in translated x64 applications

The normal application path uses `engines/ios/a64_parallel.hpp` from `Engine::resume` after a guest switch. It can run different ARM64 code on several runnable guest threads, including branches, scalar memory operations, stack accesses and NEON. It does not require a particular loop shape. Ordinary execution remains available at every scheduling boundary. Guest tracing, PC sampling, startup recording and registration bypass the pool.

- **Capacity.** The process affinity mask and an eight-CPU ceiling bound the pool. `IUWP_CPU_EXECUTORS` can lower the ceiling. A value of 1 disables both parallel batches and lookahead. The scheduler creates workers on demand, trims surplus after 16 underused decisions and releases idle workers before an indefinite wait. Each worker owns a Unicorn CPU, a translation cache and a host thread.
- **Queue ownership.** The owner selects the current thread and distinct ready peers. It skips suspended, previously charged, budget-managed and pending-result threads and contexts with stale synchronization stamps. Other threads keep their queue positions. The clock and instruction budgets are divided before dispatch. A batch grants at most 64 blocks and 4096 instructions per participant. A peer's actual charge follows its saved context to its next quantum.
- **Writable memory.** The owner stages resident pages referenced by PCs and general registers, including SP, once per guest page. The CPUs map the same writable bytes using `uc_mem_map_ptr`. Aligned single scalar accesses at block entry lock a 64-byte stripe. Larger or dynamic memory blocks hold the writer lock for the whole block. Register-only blocks need no memory lock. The owner waits for all CPUs before applying changed 64-byte lines and saved register state. Reused code addresses retire old translations before unmapping.
- **Boundaries.** The owner resolves already-resident read-only dyld slots. The workers never invoke Process callbacks. Unsupported blocks, atomics, barriers, system registers and traps stop before entry. The main CPU handles those operations. External file or Mach views, demand paging, executable writes and first-write accounting stay outside the parallel working set. A memory fault or a participant with no completed block discards the batch. The scheduler backs off for eight attempts after a failed dispatch. The private loop preview is still available when a batch cannot run.
- **Diagnostics.** With `IUWP_PROFILE_TRANSLATION=1`, the shutdown line `iNTParallel` reports completed and rejected batches, committed instructions and observed stores. The lookahead counters are independent. No parallel hit rate or performance improvement is implied by a successful unit test.

### Lite System Mode on x64

Verified launchd checks both the service policy and the `idroid` volume marker before marking its inherited boot table. Admission uses the validated display role even when a small process limit suppresses boot priority changes. Foreground applications can use up to eight CPUs, SpringBoard up to four and other display services up to two. Only foreground applications and SpringBoard use lookahead. The affinity and executor limits still apply. Launchd, proxies and ordinary daemons stay on their owner thread.

The boot UUID scopes a single set of Windows mutexes. A preview takes one permit on its worker. A batch of N tasks takes N − 1 permits because its owner waits. Acquisition never blocks. Dispatch shrinks to fit available permits or falls back to the owner without penalizing future batches. Abandoned permits are reusable. Only threads in one guest process share writable batch memory. Cross-process mappings remain excluded.

Each participating process samples Windows idle time at most once per 250 ms. Two consecutive samples below 10% idle halve its permit ceiling, down to zero. Four samples at or above 25% restore one permit. Active batches finish before a change takes effect. A scheduled wait of at least 250 ms releases workers. On subsequent rotations the scheduler also retires each pool after one second without work.

Native body records carry one-based guest register numbers. The reader checks the format tag, register range and guest words and emits its own load, poll, skip offset and direct exit. The link probe repeats callback mutation, stop/resume and code replacement during publication and replay. The scheduler tests use an inherited policy table, a separate Windows test process, controlled contention and injected load counters. They require no firmware or application.

### Correctness checks

Run `./iNT/tools/experiments/p2/run.ps1` with two or more available logical CPUs. The standalone tests force pool widths independently of the host affinity cap to exercise oversubscription. Four real block callbacks rendezvous while holding different stripe locks. Other checks cover conflicting updates, changed translations, cross-page paired writes, NEON, partial-batch rollback, suspended and pending threads, quantum charging, spin preemption, repeated growth and retirement. The full-width test checks eight guest contexts with different loop counts against an exact shared sum. The checks use architectural state, memory contents and counters. Timeouts only detect a hung test.
