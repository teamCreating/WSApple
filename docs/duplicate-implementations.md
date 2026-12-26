# Duplicate implementation review

Reviewed `9a7d022` on Windows x64. This is a snapshot of the code before any fixes.
The first two findings have executable reproductions. The APFS difference is based on
source inspection. The remaining entries describe maintenance work or intentional boundaries.

## 1. Independent launches can inherit the wrong session mode

[Root launcher](../wsapple.ps1#L31) · [Workspace session](../session/mod.rs#L189) · [IPA launcher](../iNT/tools/ipa.py#L48) · [Host](../iNT/src/main.cpp#L1100) · [Session attachment](../iNT/src/darwin/process.hpp#L3475)

The three entry points each list environment variables to drop. The root launcher
clears `WSM_SESSION` but leaves `IUWP_SUPERVISED`. A direct iOS launch with a home
then tries to join an application session without a session endpoint. Both other
launchers clear the supervision flag.

Reproduced with the [firmware-free image](../integration/darwin.py#L16). Write
`executable()` to a temporary file, create an empty home and run
`pwsh -NoProfile -File ./wsapple.ps1 ios --home <home> --bundle-id com.example.Probe <image>`
in two child processes starting with `clean_environment()`.

| Extra child environment | Exit | Result |
| --- | ---: | --- |
| None | 37 | Expected output `Darwin ARM64` |
| `IUWP_SUPERVISED=1` | 125 | `iuwp: cannot join the application session` |

Add this pair to [the launcher matrix](../integration/darwin.py#L77). Define which
session flags must be absent for every independent launch and test all three
implementations against that list. Keep workspace data selection and explicit
[supervised launches](../session/system/mod.rs#L179) under their current owners.
Taking the union of all environment lists could change a supported launch mode.

## 2. WSM can skip bytes between write vectors

[Scalar write](../wsm/src/runtime.rs#L1570) · [Vector read](../wsm/src/runtime.rs#L1611) · [Vector write](../wsm/src/runtime.rs#L1635) · [iNT counterpart](../iNT/src/darwin/process.hpp#L2365)

WSM implements two loops over the same 16-byte iovec records. A scalar write
accepts at most 16 MiB per call. The read loop stops after a short transfer.
The write loop advances to the next vector, leaving the tail of the previous
vector unwritten. Both ordinary and guarded writes reach this loop at
[dispatch](../wsm/src/runtime.rs#L971) and [guarded dispatch](../wsm/src/runtime.rs#L1220).

A firmware-free ARM64 image issued Darwin `writev` (121) to stdout with two
valid vectors, then exited. Output was captured as bytes. The short control
wrote `AAAZ` followed by `B` and produced `AAAZB`. With 16 MiB of `A` followed
by `Z` in vector one and `B` in vector two, output contained 16,777,217 bytes
ending in `AB`. The missing `Z` means the result is not a prefix of the input.

Add a regression to [phase4_files](../wsm/tests/phase4_files.rs#L19) that checks
the bytes as well as the count. Share vector traversal and short-transfer handling
inside WSM. Keep operation-specific errors explicit. A short write may stop at
the first vector or continue its remainder in order. It must never skip ahead.
iNT already shares its read and write traversal and stops on short transfers.

## 3. APFS readers can select different volume metadata

[Streaming path](../wsm/crates/wsm-fwprep/src/apfs.rs#L383) · [In-memory path](../wsm/crates/wsm-fwprep/src/apfs.rs#L614) · [Callers](../wsm/crates/wsm-fwprep/src/lib.rs#L83)

Both paths resolve the superblock, volume name and object map, walk the filesystem
and extent trees, then build the child index. Only the streaming path retries
the object map without the transaction cap if the root block cannot be read
[at lines 419–431](../wsm/crates/wsm-fwprep/src/apfs.rs#L419). The in-memory
path uses the capped map directly. The node walkers also differ in whether
they return the resource fork as an extended attribute
([stream](../wsm/crates/wsm-fwprep/src/apfs.rs#L519), [collect](../wsm/crates/wsm-fwprep/src/apfs.rs#L913)).

Test both APIs on a regular volume and a fixture with a superseded root. Decide
which snapshot each API promises before sharing index construction. Keep subtree
filtering, streaming writes and the returned metadata policy explicit. No such
volume was replayed in this review.

## Other confirmed overlaps

The order below favors changes with a clear owner and a narrow verification surface.

| Area | Shared work and suggested boundary | Regression to keep |
| --- | --- | --- |
| dyld suffixes | [Workspace](../platforms/cache.rs#L49) reimplements [the ABI predicate](../core/abi/darwin.hpp#L31) used by [iNT](../iNT/src/loader/cache.hpp#L220) and [WSM](../wsm/src/loader.rs#L212). The root crate lacks a direct ABI dependency. Compare the same fixtures first. Keep table shape and case-insensitive uniqueness in the workspace. | Lengths 1, 2, 31, 32, trailing dots and case aliases |
| App homes | [Activation](../session/mod.rs#L104) and [launch](../session/mod.rs#L159) derive isolated roots and app homes twice. Share pure path calculation. Only launch may create directories. | Missing home, named environment and two temporary windows |
| iOS workers | [Suspend, resume and terminate](../iNT/src/darwin/system_process.hpp#L533) each scan bindings, open a process and check that the binding is still live. Return a retained handle and slot from one lookup. Preserve access masks and counter behavior. | Stale binding, nested suspend, resume at zero, termination |
| Preferences | [Two plist predicates](../iNT/src/darwin/system_process.hpp#L249) differ only by the allowed root. Share the leaf check and retain named entry points. | Managed and ordinary roots, with and without the private prefix |
| GPU batches | [CPU-backed draws](../iNT/src/guest/metal.m#L1568) and [resident draws](../iNT/src/guest/metal.m#L1643) repeat the same item header and state copy. Share the item writer. Keep the resident clear-color prefix, lock order and single-item path separate. | [Render passes](../iNT/tests/gpu.py#L168), multi-draw and clear-only passes |
| IPC memory | [Guest reads](../core/ipc/src/vm.rs#L1168) and [internal reads](../core/ipc/src/vm.rs#L1285) repeat page fragments and zero filling. Share only the copy from an already selected page. | Partial backing, page boundary, guest read permission and fault address |
| Dynarmic | [Run](../engines/dynarmic/mod.rs#L221) and [step](../engines/dynarmic/mod.rs#L262) duplicate bridge binding, fault reset, cache invalidation and context loading. Extract setup next to the existing finish routine. | Single step, cache invalidation retry and pending exit |
| Boot IPC | [Status and poll exports](../iNT/tools/wsm/phase3/boot.rs#L307) duplicate result length checks and copying two-word rows. Share output handling inside Rust. Retain both exports and poll-specific flags. | Empty input, limit, result count and order |
| DNS-SD | [TXT](../iNT/src/network/dnssd_loopback.hpp#L212) and [SRV](../iNT/src/network/dnssd_loopback.hpp#L235) repeat single-answer selection and owner matching. Keep type-specific decoding separate. | Missing, duplicate and expired answers |
| dyld slide chains | [V3](../wsm/crates/wsm-fwprep/src/cache/dsc.rs#L412) and [V5](../wsm/crates/wsm-fwprep/src/cache/dsc.rs#L486) repeat the page loop and file I/O. Preserve each version’s pointer layout and next-offset decoding. | Empty pages, last entry, both versions |
| LZFSE | [Literal](../wsm/crates/wsm-fwprep/src/codec/lzfse.rs#L590) and [value](../wsm/crates/wsm-fwprep/src/codec/lzfse.rs#L639) tables repeat state distribution. Share state transitions and keep entry types separate. | Zero frequency, small tables and decoded output |
| AEA readers | [Buffer](../wsm/crates/wsm-fwprep/src/aea.rs#L428) and [random reader](../wsm/crates/wsm-fwprep/src/aea.rs#L859) repeat root header processing. Compare reader results on identical fixtures before moving shared parsing. | Same metadata, output and errors in both paths |
| Build setup | [iNT probe](../iNT/tools/wsm/build.ps1#L48) and [WSM build](../wsm/scripts/build.ps1#L25) duplicate MSVC, CMake and Ninja discovery. Both already load [common tools](../tools/wsm/dynarmic.ps1). Keep their build trees separate. | Plain PowerShell and an initialized x64 developer shell |
| Test fixtures | [Worker](../iNT/tests/system_gpu.cpp#L41) and [panel](../iNT/tests/system_gpu_panel.cpp#L76) repeat clear-payload and BGRA helpers. Four matching stub pairs exist under [gpu](../iNT/tests/gpu/) and [system](../iNT/tests/system/) for Foundation, IOKit, Metal and QuartzCore. Check [actual link inputs](../iNT/tests/bridge.py#L55) before removing files. | Build both bundles and run both consumers |

## Boundaries worth retaining

- [Task-name broker](../core/ipc/src/ipc/kernel/boot_image.rs#L87) and [foreground receiver](../core/ipc/src/ipc/kernel/boot_image.rs#L101) have nearly identical control flow but require different identities and prior roles. Keep independent role checks.
- The [C# shortcut](../iNT/src/library/ShortcutIdentity.cs#L23) and [C++ host](../iNT/src/windows/desktop.cpp#L34) must produce identical AppUserModelIDs. Compare their output for the same directory. Missing directories have different meanings during shortcut creation and runtime activation.
- [Guest texture layout](../iNT/src/guest/metal.m#L300) and [bridge upload layout](../graphics/vgpu/bridge/draw.rs#L168) overlap on a subset of formats. Test agreement on that subset. Guest-only formats and independent host bounds checks serve separate purposes.
- [System](../iNT/src/windows/gpu_broker.hpp#L14) and [application](../iNT/src/windows/gpu_app.hpp#L10) GPU paths already share [DLL lookup](../iNT/src/windows/gpu.hpp#L13). Preserve process ownership, shared-texture requirements and clear-only support.
- The [workspace shortcut](../tools/ios-shortcut.ps1#L35) and [library shortcut](../iNT/tools/desktop-shortcut.ps1#L27) launch different executables. Both use the shared C# identity implementation. Only the workspace selector knows about temporary homes.

## Coverage and limits

Compared Git blob IDs across 830 tracked files. The seven identical-content
groups were four stub pairs, two license pairs and one group of nine third-party
attribute files. No complete implementation files were identical.

Scanned 622 source files containing 159,471 physical lines, including 41 under
`iNT/third_party`. The scan covered Rust, C, C++, Objective-C, Python, PowerShell,
C#, Go, assembly and include fragments. It excluded untracked build output.
Documentation, locks, UI markup and other non-source files received the whole-file
comparison only. Third-party copies are excluded from the cleanup recommendations.

- Token comparison found 78 matching block pairs of at least 80 tokens, including
  53 within a file and 25 across files. Pairs can overlap.
- Tree-sitter supplied 4,824 candidate bodies of at least 24 tokens. The scan
  compared exact sequences, identifier-normalized shapes and similar sequences
  after a shared four-token filter. The similarity threshold was 0.73. Assembly
  received token comparison only. Near-match scoring skipped bodies over 2,500 tokens.
- Of 605 candidate function pairs, 549 involved no third-party file. Those
  comprised 13 equal token sequences, 48 matching shapes and 488 approximate
  matches. Repeated test setup, overloads, adapters and ABI callbacks all
  contribute to those totals. A pair count cannot be converted to removable
  lines or a defect count.
- Manual review followed callers for selected candidates and compared policies
  across languages. Tokenization and parsing are heuristic. Conditional
  compilation, macros and different algorithms can hide equivalent work.

The Windows x64 release build and the existing [Darwin matrix](../integration/darwin.py)
passed. The two focused probes above exposed cases outside that matrix.
The review did not run every project test, native Windows ARM64 or a full guest boot.
