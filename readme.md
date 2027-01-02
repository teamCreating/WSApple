# WSUAP — Run iOS apps and macOS ARM64 programs on Windows

[简体中文](README.zh-CN.md) · [Quick start](#quick-start) · [Compatibility](docs/compatibility.md) · [Run an IPA](#run-an-ipa-on-windows) · [System mode](#ios-system-mode) · [macOS](#macos-command-line-tools)

<img align="right" src="docs/images/wsuap-logo.png" width="100" alt="WSUAP logo">

---
# IMPORTANT: This project is currently in the alpha stage of development. Expect bugs, incomplete features, and breaking changes. It is not yet ready for production use.

WSUAP (Windows Subsystem for Universal Apple Platforms) is an experimental compatibility layer for Windows x64. It translates ARM64 instructions and provides Darwin system calls, file access and Mach IPC inside Windows processes.

You can open a supported iOS app in its own window, boot SpringBoard or run macOS command-line tools. [Check the test results](docs/compatibility.md) before preparing firmware.

## Screenshots

<table>
<tr><th>iNT · iOS Home Screen</th><th>WSM · macOS login</th></tr>
<tr>
<td align="center"><a href="docs/images/ios-system-mode-24c69.png"><img src="docs/images/ios-system-mode-24c69.png" width="164" alt="iOS SpringBoard on Windows with widgets and five app icons"></a></td>
<td align="center"><a href="wsm/docs/images/lock-screen.png"><img src="wsm/docs/images/lock-screen.png" width="658" alt="macOS graphical login in an upstream WSM window on Windows"></a></td>
</tr>
</table>

**iOS System Mode v0.1.0** reached SpringBoard on cold boot 249 (iPhone14,7 · D27AP · 24C69). This run showed the Mercury wallpaper and five app icons. App interaction and restart recovery need separate tests.

**macOS** login was captured by [upstream WSM](wsm/README.md). Desktop interaction and logout are still under test here.

## Quick start

**Try either sample without Apple firmware.** Install Git and PowerShell 7.3 or later on Windows x64. Run the commands from the repository root with internet access for the first build.

### Run an ARM64 iOS program

Install `uv`. The default iNT build prepares Python and Zig.

```powershell
./build.ps1
./wsapple.ps1 ios ./iNT/build/hello Windows
$LASTEXITCODE
```

Expect `Hello from ARM64 iOS!` and the argument `Windows`. The sample deliberately exits with **42** so you can check that Windows received the guest exit code.

### Test the macOS execution engines

Install Rust 1.90 for `x86_64-pc-windows-msvc`, Visual Studio Desktop development with C++ and CMake.

```powershell
./build.ps1 -Target WSM
./wsapple.ps1 macos
```

WSM runs the same ARM64 sample with its interpreter, baseline JIT and Dynarmic. Look for `match interpreter` and `Hello from WSM arm64!`.

### Set up the Windows launcher

Follow the [WinUI 3 launcher guide](launcher/README.md), run `./build.ps1 -Launcher` and open `build/Launcher/WSUAP.Launcher.exe`. The C++/WinRT window uses the [WSM launcher](https://github.com/teamCreating/wsm/tree/b054a4d59f398e1c2b21d7d4a3ecb19167c84c9d/launcher) layout. Choose an existing system directory on Home or open Firmware to install an IPSW from disk or the Apple CDN. The launcher can start system mode and manage IPA packages. See [Windows builds and verification](docs/windows-release.md) for prebuilt packages.

## Run an IPA on Windows

With a prepared [iOS system root](docs/ios-system-mode.md) containing UIKit resources, you can open an app without booting SpringBoard. These commands build the UIKit bridge and bundled TapLamp test IPA, run offline tests and open TapLamp.

```powershell
./build.ps1 -Target iNT -Test
$bootRoot = Join-Path $PWD '.local/ios-24C69/firmware'
./wsapple.ps1 ipa --library ./.cache/apps install ./iNT/build/TapLamp.ipa
./wsapple.ps1 ipa --library ./.cache/apps list
./wsapple.ps1 ipa --library ./.cache/apps run --uikit --window --reuse-window `
    --sysroot $bootRoot --display 360x540 org.ioswine.fixture.taplamp
```

Repeat `run` to bring the existing window forward. For your own trusted, unencrypted ARM64 development IPA, see [on-demand iOS services](iNT/docs/APPLICATION_SERVICES.md) and [desktop shortcuts](docs/phase5b-ios.md).

- For the graphical library, install the .NET 10 SDK, build with `./build.ps1 -Library` and open `./iNT/build/Library/iUWP.Library.exe`.
- Optional builds with `./build.ps1 -Npu` can offload supported Core ML models to Intel AI Boost. See [NPU inference and fallback](iNT/docs/NPU.md).

## iOS system mode

Use an iOS IPSW you have permission to use. Follow the [system mode guide](docs/ios-system-mode.md) to build the session bridge and graphics plugins and extract matching system files, dyld cache and service resources. This example uses the D27AP paths from the guide.

```powershell
$bootRoot = Join-Path $PWD '.local/ios-24C69/firmware'
$data = Join-Path $PWD '.local/ios-24C69/data-idroid'
./wsapple.ps1 ios --check-system $bootRoot
```

After the check passes, boot in the same shell.

```powershell
./wsapple.ps1 ios --boot --sysroot $bootRoot --system-data $data --service-profile idroid `
    --network off --boot-process-limit 192 --boot-clock-divisor 6 `
    --display 390x844@3 --window
```

- **[Lite (iDroid)](docs/ios-system-mode.md) is the only active iOS System Mode profile.** Use it for development, testing, performance comparisons and acceptance. Full service work is on hold. Lite skips setup and disables the guest lock screen by default.
- Start with a new or empty `--system-data` directory and reuse it for subsequent boots. Keep historical Full volumes and measurements separate.
- This example caps guest processes at 192 and slows the offline guest clock under heavy load. Omit `--boot-clock-divisor 6` for normal timing.

The standalone library and system Home Screen track installs separately. Check the [system IPA queue](docs/system-ipa.md) with `./wsapple.ps1 system-ipa --system-data $data status`.

## macOS command-line tools

After building WSM, set `$ipsw` to your local Apple Silicon firmware and choose a new output directory. This example uses macOS 26C62 and board `j313ap`. For an existing runtime with `manifest.json`, start at `verify`.

```powershell
$ipsw = 'D:/Firmware/UniversalMac_27.3_26C62_Restore.ipsw'
./wsm/target/release/wsm-fwprep.exe install --ipsw $ipsw --board j313ap --out ./wsm/runtime-out
./wsm/target/release/wsm-fwprep.exe verify --dir ./wsm/runtime-out
./wsapple.ps1 macos run --runtime ./wsm/runtime-out -- /bin/echo hello
```

Pass the guest path and arguments after `--`. Expect `hello`. System services and graphical login require a [complete WSM runtime](wsm/README.md).

## Architecture

[iNT](iNT/README.md) runs iOS binaries and handles UIKit windows and input. [WSM](wsm/README.md) provides a Rust runtime for macOS. Both use shared [Mach-O and Darwin ABI code](core/), [execution engines](engines/) and [graphics bridges](graphics/). The platforms maintain separate system files and writable data.

In iOS system mode the PID 1 host runs the firmware's `launchd` and manages Mach ports and messages. Services run in separate Windows processes and communicate with the session over private pipes. SpringBoard draws the Home Screen and backboardd handles input and compositing.

[Architecture overview](docs/architecture.md) · [iOS boot and graphics](docs/ios-architecture.md) · [Module boundaries](ARCHITECTURE.md) · [WSM design](wsm/docs/02-design.md)

## Development and testing

Build both hosts and the x64 session bridge, then compare task ports, stdout and exit codes using the same Mach-O binary.

```powershell
./build.ps1 -Target All
./test.ps1 -Suite Shared
```

| Coverage | Run from the repository root |
| --- | --- |
| Module dependencies and launcher | `./test.ps1 -Suite Quick` |
| iNT processes, IPC and boot | `./test.ps1 -Suite SystemBoot` |
| WSM workspace | `./test.ps1 -Suite WSM` |
| Both hosts and shared tests | `./build.ps1 -Target All -Test` |

<details>
<summary>Firmware tests and native session tools</summary>

Replace the firmware paths below. Phase 4 also accepts a single platform.

```powershell
./build.ps1 -Target iNT -Test -Bridge
./test.ps1 -Suite Phase2 -Sysroot .local/ios-24C69/firmware -MacRuntime .local/mac-26C62/firmware
./test.ps1 -Suite Phase4 -IosSysroot .local/ios-24C69/firmware `
    -MacRuntime .local/mac-26C62/firmware -Evidence .local/phase4
```

### Standalone apps and system sessions

```powershell
./wsapple.ps1 ipa open ./Example.ipa --sysroot D:/ios/sysroot --trace-services
./wsapple.ps1 ipa --library ./.cache/apps list
./wsapple.ps1 ios --boot --sysroot ./.cache/ios --system-data ./.cache/ios-data
./wsapple.ps1 macos run --runtime ./wsm/runtime-out -- /bin/echo hello
```

The root script passes arguments through to the selected host and returns its exit code. Run module-specific commands from `iNT/` or `wsm/` as appropriate.

Build the native tools in Visual Studio x64 Developer PowerShell. Follow the [workspace guide](docs/phase1.md) to configure firmware.

```powershell
cargo build --locked --release -p wsapple
./wsm/target/release/wsapple.exe session --help
./wsm/target/release/wsapple.exe window --help
```

</details>

WSUAP distributes no Apple firmware, apps or user data. Use only trusted files you have permission to run. Read the [iNT security model](iNT/docs/SECURITY_MODEL.md). Dependencies and references include [iDroid](iNT/third_party/idroid/README.md), [Dynarmic](tools/wsm/sources.lock) and [reims-vgpu](wsm/docs/reims-vgpu.md).

[Roadmap](docs/phases.md) · [iNT testing](iNT/docs/TESTING.md) · [Change log](walkthrough.md)
