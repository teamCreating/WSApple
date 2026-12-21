# Walkthrough

## 2026-12-19T17:23:50+08:00 Import iNT under /iNT

Import A-BenLi06/iNT at f1da472727e4a0c861e0e11670fee032a949e8e9 from codex/ios27-userspace. Keep the original Git tree intact under iNT and retain the source commit as the second parent so its history remains available. The existing root readme.md stays unchanged.

## 2026-12-20T01:06:12+08:00 Import WSM under /wsm

Import teamCreating/wsm main at 429c99477066133dc453f884d4fed467cc7fdd5f as a subtree. Retain the upstream commit as a second parent and verify that iNT and the root readme remain unchanged.

## 2026-12-20 02:42:49 UTC+08:00 · WSApple 架构总览与 Phase 0–6 实施路线

将已确认的双目标架构、Rust 与 C++ 模块分工、会话管理和窗口迁移规则整理到 docs/architecture.md。参照 WSM 的阶段验收流程，在 docs/phases.md 记录并行开发线、依赖、通过条件及回归证据。区分上游已有记录与 WSApple 待复测项目，避免以首帧代替实际交互验收。

已检查文档相对链接、两张 Mermaid 图的代码块和各阶段标题。仅更新文档，未运行项目构建或改变开发中的源码。

## 2026-12-20T04:01:21+08:00 Phase 1 firmware preparation and isolated data

Built the root Rust CLI on the plan in `08e6b91`. It registers prepared iNT and WSM directories in place or stages a local IPSW with the existing extractors. The platform adapters check the firmware identity, follow the host's cache selection order and record each file's UUID, length and SHA-256. Repeating these checks before launch catches missing files and same-size replacements before a guest can write data. The WSM CLI and library share the default board.

Kept guest system roots separate from the default, named and temporary data volumes. Absolute paths survive a working-directory change. Windows path checks reject junctions while allowing case variants of the same workspace. Shared the iOS container layout with the installer and its two packaging paths. Each macOS volume is initialized once so reopening preserves user preferences. Only the child receives its data mapping. Distinct temporary directories prevent one cleanup from touching a concurrent session.

Added a PowerShell 7 suite, CLI tests with synthetic iOS and macOS inputs, a reusable APFS fixture for WSM and a real iOS Foundation probe. Updated the roadmap and [Phase 1 guide](docs/phase1.md) with the commands, environment mapping, cache identities and validation limits. Local firmware, toolchains and build products are excluded from Git.

On Windows 11 Pro x64 build 26300, the 13 root unit tests, both CLI scenarios, 15 WSM firmware tests and 25 iNT launcher tests passed. One upstream diagnostic requires an external IPSW and was ignored. Formatting, Clippy and relative documentation links passed. The real iOS 27.3 (24C69) sysroot had 87 cache files. An existing iNT host reopened the same application from another directory with A, B and an empty temporary domain. The guest observed EROFS for the loader. A separate temporary run printed `dyld_v1`, exited 0 and left no session data.

The incomplete iOS restore image failed authentication during UIKit extraction and produced no workspace. Complete iOS extraction, real macOS firmware and guest write protection, Windows 10 22H2 and ARM64 remain pending. The synthetic macOS check exercised WSM preparation and GuestVfs. Phase 0's separate execution baseline remains unverified.

## 2026-12-20T15:50:50+08:00 Build the native WSM host for Phase 1

The imported WSM checkout expects a local Dynarmic source tree. The current x86sim branch includes Linux-only memory APIs, so the Windows build now shares the archive checksums and Win64 adaptations already used by the iNT experiment. Run `./tools/prepare-wsm.ps1` once to stage only those dependencies into the ignored WSM vendor directory. The build uses Ninja from the developer shell when available. The C++ bridge keeps interpreter threshold support for newer versions and rejects a nonzero threshold when the pinned version only offers a JIT.

Verified a fresh vendor install against the complete iNT source preparation, including recursive file comparison. The two Dynarmic trees matched. Built WSM release binaries with MSVC x64, CMake 4.3.1 and Rust 1.100.1. The demo, all three loader tests and seven of eight VM tests passed. The remaining test stopped at XPACI with UndefinedInsn at 0x100040008. Phase 1 can check guest file operations with a static Mach-O. Dynamic startup and the full Phase 0 baseline remain separate.

## 2026-12-20T16:14:39+08:00 Verify both real Phase 1 restore images

Downloaded the full iPhone14,7 24C69 and UniversalMac 26C62 restore images from Apple and matched their catalog SHA-256 and SHA-1 digests. Prepared separate iOS and macOS 27.3 workspaces for d27ap and j313ap. Checked BuildManifest and the extracted system versions. All 87 iOS and 82 macOS cache files matched the saved inventories before and after testing. Removing a cache member or changing one byte in disposable copies stopped both launchers before session allocation and identified the file.

Added an opt-in static ARM64 Mach-O probe and Rust integration test to the PowerShell Phase 1 suite. The probe runs inside WSM to check the mapped cache and guest filesystem without requiring the Phase 2 dynamic loader. Disposable workspaces keep the original volumes clean. Both platforms wrote A, B and C in default, isolated and temporary sessions, then reopened from another working directory with A, B and no temporary marker. Both guests received EROFS when opening the loader for writing. Its hash remained unchanged on each platform.

The combined suite passed on Windows 11 Pro x64 build 26300 with PowerShell 7.7, Rust 1.100.1 MSVC and Python 3.14. It covered 13 unit tests, two CLI scenarios, 15 WSM preparation tests, 25 iNT launcher tests, the iOS Foundation and sysroot probes and six WSM guest launches. The separate TapLamp test passed using the existing IPA and UIKit bridge. WSM verified 542,284 filesystem entries, 355 registry nodes and 18,577 trust cache entries with zero instruction patches. A separate rootfs metadata and length check found zero errors.

Recorded commands, hashes, volume mappings and remaining limits in [Phase 1](docs/phase1.md). Firmware and generated files stay local. The separate Dynarmic XPACI failure remains open. Dynamic macOS startup, the full Phase 0 baseline, Windows 10 22H2 and Windows on ARM64 remain unverified.

## 2026-12-20T16:20:49+08:00 Enable automatic pushes in the local WSApple checkout

Pushed the two Phase 1 verification commits to origin/codex/phase1. Installed a local `post-commit` hook under `.git/hooks` so a successful commit pushes the current branch to the same name on origin. The hook sets the upstream on first push, skips detached HEAD and branches tracking other destinations, and reports push failures without forcing an update. The hook belongs to this clone and does not change settings for other checkouts.

## 2026-12-20T23:43:52+08:00 Phase 5B iOS windows and Windows shortcuts

Added `wsapple window`, a console-free shortcut target and a PowerShell 7 link creator. Both entry points verify the Phase 1 workspace and select the same environment as `run`. A workspace installs a versioned bundle once in `Apps`. The launcher and native host hold the installation open while the app and approved helpers use the selected environment's data. This keeps updates, the installer icon and helper approvals separate from window identity. iNT chooses the presenter and stages UIKit on demand. Networking is off.

The native presenter uses the selected home directory's Windows file ID for taskbar grouping and reactivation. Persistent links carry that ID. A temporary link allocates a fresh volume on each open and the launcher holds it through host exit. Used the Unicode Shell link interface for WSApple and the two iNT writers after reproducing missing paths with WScript on Chinese names. The tests read the full arguments from the Shell property store because the automation object's Arguments property truncated them to 259 characters.

Rebuilt the x64 host with Zig 0.14.1 and the cached Unicorn 2.1.4 library. FileManager initially failed to create a remote render context with a stale local bridge. Rebuilding the UIKit bridge from this checkout fixed startup without changing the guest. The build used cached Zig and Darwin linker tools. This was a targeted build, with individual iNT regressions.

Added `./test.ps1 -Suite Phase5B-iOS` and [the setup and acceptance record](docs/phase5b-ios.md). On Windows 11 Pro x64 build 26300 and iOS 27.3 (24C69), actual Shell links restored Calculator and FileManager with the same process and window handles. The two Calculator captures matched byte for byte after 2 + 3. The named environment retained an empty history and the two temporary instances released their own data. FileManager preserved the edit sheet and unsaved Chinese text through reactivation. Cancel preserved the original bytes, and Save persisted `Start中文测试` as UTF-8. Four local shortcuts also opened and closed with tracing disabled. Forced startup errors twice to verify the test job removed hidden dialogs and the temporary data was released.

Passed the real iOS and macOS Phase 1 volume and write protection checks, 14 root unit tests, both synthetic CLI scenarios, 15 WSM preparation tests, 26 iNT launcher tests, the ARM64 guest helper regression, iNT PowerShell shortcut checks and WPF library tests. One external WSM diagnostic remained ignored. Formatting and strict Clippy for the library and binaries passed. Strict all-target Clippy still reports pre-existing `err_expect` in `platforms/macos/tests.rs` and `too_many_arguments` in `wsm/src/vm.rs`.

The private desktop tests use committed Win32 IME messages and taskbar property readback. Physical candidate selection, taskbar clicks, Windows 10 22H2 and Windows on ARM64 remain unverified. This covers the standalone iOS path. System session expansion, SpringBoard and window handoff remain separate. Firmware, IPAs, generated links, build products and captures stay local.

## 2026-12-21T01:21:34+08:00 Phase 5B iOS embedded framework verification

Reproduced the 交路查询 2.5.3 (130) failure with the previous x64 host. System dyld found the embedded framework, but F_ADDFILESIGS_RETURN returned EACCES. Its unencrypted ARM64 library matched all 85 SHA-256 pre-encryption slots in the v0x20500 CodeDirectory. Of the ordinary slots, 53 differed. The host now selects the complete plaintext table for read-only app dylibs with a valid encryption range and zero cryptid when the table is present. It bounds the table between metadata and special slots and verifies every page before registration. The system, runtime and detached verification paths retain ordinary page hashes. No guest files are rewritten.

Added signature tests for partial pages, changed bytes, mixed hashes, invalid offsets, unterminated metadata, wrong image types and encrypted or malformed commands. Rebuilt the x64 host and signature test with Zig 0.14.1. The signed probe, UIKit bridge, rpath library and firmware trampoline passed signature and corruption checks. All four system dyld framework tests passed. The new host rejected a disposable copy of the real framework with the last covered byte changed.

Added the optional `-RoutingIpa` check and [acceptance instructions](docs/phase5b-ios.md#embedded-framework-regression). The test checks the IPA digest, signed byte count, executable mapping, Query to Favorites navigation, reactivation and unchanged installed files. Both the standalone case and combined Calculator, FileManager and routing suite passed on Windows 11 Pro x64 build 26300 with iOS 27.3 (24C69). The combined run retained PID 38200 and HWND 2626908. Favorites and restored PNGs had identical SHA-256. All 14 root tests, both synthetic CLI cases and 26 launcher tests passed. The separate headless capture needed an explicit instruction budget. Networking stayed off, so online queries remain untested. The app, firmware, logs and images remain local.

Fetched origin before integration. The 5B branch matched its upstream at dfd8d66. Neither main at 5350f56 nor wsapple-modules at a8f65c5 contained this signing change. Kept the fix on 5B and left the unrelated main integration separate.

## 2026-12-21T10:27:06+08:00 Phase 4 system boot and on-demand services

Added [wsapple session](session/system/mod.rs) and [the acceptance record](docs/phase4.md). A running app must keep its process and IPC rights when a second app adds a dependency. The coordinator now verifies and locks one volume, starts guest PID 1 before admitting apps and distinguishes catalog entries from live workers. Each worker starts suspended and joins a separate Windows Job before it can spawn children. Startup failures retire the affected tree. Shutdown also waits for descendants before releasing temporary Data, with a bounded wait for Job accounting.

On iOS, combined the UIKit, boot and Home extraction manifests and added the IPSW static trust cache. Fixed the nested checkout's bridge patch application. PID 1 creates the shared Mach kernel and hands the parent a separate endpoint per listener and client, including clients with empty grants. System workers keep private bootstrap pipes. Supervised workers follow the coordinator lifetime and honor explicit limits. The trace checker now matches guest delivery, sender task, transferred rights, reply IDs and the read-only mapping across three independent logs.

On macOS, adapted Dynarmic instruction fetch to WSM's canonical-address ABI, covering XPACI, tagged data pointers, counter reads, extended loads, FJCVTZS and atomic CASP without rewriting guest bytes. Made the spawned worker path explicit for Cargo's current test layout. The core boot barrier observes the bootstrap right and final service images without consuming the first task. Prepared root's temporary directories for deferred preference writes. The coordinator checks launchctl before registering a requested system job and leaves activation to demand.

Built the x64 iNT host with Zig 0.14.1 and cached Unicorn 2.1.4, rebuilt its bridge and ran the suite with a separate build and again with the default build paths. On Windows 11 Pro x64 build 26300, iOS 27.3 (24C69) SpringBoard obtained a live notification port through launchd and received MIG 1123 from notifyd for request 1023. macOS 27.3 (26C62) launched configd, opendirectoryd and notifyd, passed notifyutil state and notification checks, then activated cfprefsd through Mach IPC. Independent defaults and plist reads matched. The standalone firmware regression found the original core PIDs alive after 25 seconds.

The ARM64 editor retained its PID, connection, unsaved UTF-8 draft and two undo levels across successful service expansion, reuse, timeout and a guest breakpoint on both platforms. The iOS editor completed 16 exchanges after one lookup. An ungranted client failed lookup. The suite checked worker exit by Windows handle. Additional live checks covered a second coordinator on a locked volume, invalid input, EOF, trace-free iOS boot, empty grants with no services, temporary volume cleanup and the documented macOS example.

Passed both firmware and firmware-free `./test.ps1 -Suite Phase4` runs, including 15 root unit tests, two synthetic CLI scenarios, 70 WSM library tests, 52 Phase 4 integration tests, 12 VM tests and two iOS trace tests with 12 negative cases. Also passed the two macOS firmware tests, nine bridge tests, 25 iNT SystemRoot tests, 26 WSM loader and IPC tests, the macOS firmware trust check and both real Phase 1 data regressions. Root formatting and strict library and binary Clippy passed. Local firmware, builds and detailed logs remain ignored.

The sessions use the in-tree macOS transport and iNT's pinned IPC bridge. Hardware pointer authentication, full guest shutdown, graphical interaction and window handoff remain outside these checks. iOS still reports missing Jetsam high-watermark and event recording calls. The macOS core profile omits additional services. Windows 10 22H2 and Windows ARM64 remain untested.
