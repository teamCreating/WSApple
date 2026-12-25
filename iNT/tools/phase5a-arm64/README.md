# WSApple Phase 5A: native component preview for Windows ARM64

**Component tests only.** This is not a bootable iOS distribution. The native
backend runs freestanding ARM64 code directly, without Unicorn or an x64 host.
It does not support ARM64e pointer authentication, dyld/shared-cache startup,
workqueues or deferred waits. It cannot boot launchd, display SpringBoard or
launch Settings. Firmware checks inspect files only.

## Run

Use Windows on ARM64 with PowerShell 7 (ARM64). Extract the entire ZIP to a
writable directory. Open that directory in PowerShell and run:

~~~powershell
pwsh -NoProfile -File ./test.ps1
~~~

No network, firmware, Python, external session daemon or administrator rights
are needed. Only run the supplied trusted fixtures. The native backend is not
a sandbox. Do not substitute untrusted Mach-O files.

The 16 checks cover native memory, thread-local storage, scene state, touch,
digitizer events, two boot IPC paths through iuwp_phase3.dll, and eight ARM64
Mach-O programs. Each check has a 60-second timeout. The script checks guest
exit codes and output, including the expected nonzero exits of hello and memory.

For four more checks, pass an existing, extracted Phase 5A sysroot that you
are authorized to use (24C69 is the reference build):

~~~powershell
pwsh -NoProfile -File ./test.ps1 -Sysroot D:Phase5Aoot
~~~

This checks dyld and the shared cache, then verifies the signed pages and
StaticTrustCache membership of launchd, SpringBoard and backboardd. The root
must contain StaticTrustCache, sbin, usr and System. See phase5a.paths for the
project's extraction list. No firmware is included.

Exit 0 means all requested checks passed; exit 1 means a failure. Review
results-*/report.json before sharing it (errors can include local paths).
The report always says systemBoot: not-run. Please include the device model,
Windows build and report when filing a test result. This preview was
cross-compiled on x64; native execution needs ARM64 hardware validation.

## Rebuild from the matching WSApple release tag

On Windows x64, install PowerShell 7.3+, Git, Visual Studio C++ ARM64 tools,
Windows SDK, Rust 1.90.0 with aarch64-pc-windows-msvc and Zig 0.14.1.
Run from the repository root:

~~~powershell
pwsh -NoProfile -File iNT/tools/wsm/phase3/build.ps1 -BootArm64 -OutputDirectory iNT/build
pwsh -NoProfile -File iNT/tools/phase5a-arm64/build.ps1 -Zig C:zigzig.exe
~~~

The default output is iNT/build/phase5a-native-arm64.zip. The release tag
contains the host, fixtures and WSM bridge modifications under iNT, including
the patches and locked Rust dependencies list in tools/wsm/phase3. The pinned
WSM upstream source archive and GPLv3 license are in third_party/wsm. Place
the archive in iNT/.cache/wsm-phase3 to reuse it instead of downloading it.
See third_party for additional project notices and licenses. The separate
bridge-source ZIP includes the patched GPL-3.0-only library, vendored crates
and their licenses. To rebuild just that library, run the following in the
extracted source directory from an ARM64 MSVC developer shell:

~~~powershell
cargo build --offline --locked --release --lib --target aarch64-pc-windows-msvc
~~~
