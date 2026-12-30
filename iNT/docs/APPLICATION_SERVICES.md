# Open an IPA with on-demand iOS services

Use a trusted, unencrypted ARM64 development IPA and a prepared iOS system directory.
From the workspace root in PowerShell 7, set the system location once per shell.

```powershell
$env:IUWP_SYSROOT = 'D:/ios/sysroot'
./wsapple.ps1 ipa open ./Example.ipa
./wsapple.ps1 ipa open ./Example.ipa --trace-services
```

`open` checks `--sysroot`, then `IUWP_SYSROOT`, then an absolute path in
`iNT/.cache/application-sysroot.txt`, then `iNT/.cache/sysroot`. An invalid selection
stops the launch. The IPA cannot supply host programs or select system firmware.
The launcher uses the existing app library under `%LOCALAPPDATA%/iUWP/Apps`.
To use a separate library, place `--library PATH` between `ipa` and `open`.

The launcher checks the archive and compares its SHA-256 digest with the current
installation. An unchanged package reuses the same version. An update retains
app data and gets a fresh version for clipboard grants. The launcher checks the
selected version again before starting. Use `--headless` for a command-line guest,
or `--display 390x844 --frame NEW.bmp` to capture a frame instead of opening a window.
A capture may need a larger `--instruction-limit` for engines with long startup times.

## What starts

The default host with a prepared system directory uses the same discovery code
for `open` and installed-app `run`. Dedicated multi-app clipboard sessions own their
own grants. Custom hosts and custom dyld or cache launches keep their existing
configuration.

| Signal | Action |
| --- | --- |
| Embedded display symbol | Use the app's presenter. Otherwise the visual launcher stages UIKit. |
| Metal, MetalKit or a supported Metal import in the executable, a framework or a dylib | Stage the local GPU bundle and enable pipelined submission when the bridge is available. Set `IUWP_METAL=0` to disable discovery or `WSM_REIMS_DLL` to select an absolute bridge path. |
| A single declared app group | `open` maps that name into the app's private data unless a selection was supplied. Multiple groups require a selection. Use `--no-auto-group` to disable inference. No group is shared across apps. |
| UIKit or notification imports | On x64, register the original notification listener when matching firmware and WSM components are available. A queued message starts the worker. |
| UIPasteboard import | With the x64 WSM components installed, offer a session-private board. The first message starts the guest worker. Windows clipboard transfer still requires an explicit or saved grant. `--no-pasteboard` disables both discovery and saved grants. |
| Application service under `XPCServices/*.xpc` | Register a private listener using its bundle identifier. Only queued requests start the worker. Each worker has a temporary home and networking off. The session reaps workers on exit. |
| Trust and Keychain calls | The existing host handles supported calls. On the translated host, the original trust worker can start on a supported request when the system directory supplies it. Keychain storage is process-local. |

The launcher uses the installed UIKit and GPU components. On Windows x64 the
private catalog needs `iNT/build/phase3-sessiond.exe` and `iNT/build/iuwp_phase3.dll`.
The board also needs `iNT/build/Runtime/iUWPPasted`. See the [iNT setup](../README.md)
for the build and firmware procedures. No packages are downloaded on launch.

## Diagnostics and limits

`--trace-services` prints a plan on stderr, then up to 256 distinct bootstrap
lookup results. A planned capability does not establish that the app used it.
A `session` lookup returns a route. `service-start` and `service-exit` describe
actual worker lifetimes. `unresolved` can be an optional probe. Check the guest's
exit status and observed behavior before attributing a failure to a lookup.

Private services must be thin, unencrypted ARM64 executables in application
`XPC!` bundles. The catalog supports at most 16 services per session. The worker
must implement a supported Mach or XPC protocol. System jobs, extension bundles,
arbitrary launch arguments, and system or runtime aliases cannot be installed
by the app. The runtime is intended for trusted code.

## Original notification service

`--original-notifyd` requires a unique, enabled notification listener in
`System/Library/xpc/launchd.plist` and the original `usr/sbin/notifyd` executable.
`--no-notifyd` opts out. Neither option changes the application's timeout.

If both files are absent from a sparse system directory, set `IUWP_SERVICE_SYSROOT`
or write an absolute directory path to `iNT/.cache/application-service-sysroot.txt`.
Only use trusted firmware. The build and primary arm64e cache UUID must match.
The launcher copies only the selected worker into the private service session.
It does not import launch arguments, other jobs or guest-supplied service paths.

The application catalog has no launchd event subscribers. It provides the initial
empty event list to the publisher. Clients share read-only notification counters
within the session. Only the listener can create or write them. The original daemon
handles libnotify registration, state and delivery. This does not enable remote
push or provide an iCloud connection.

To check demand and retirement with real ARM64 guests on an x64 build, run

```powershell
./iNT/.venv/Scripts/python.exe -B iNT/tests/application_services.py --sysroot $env:IUWP_SYSROOT
./iNT/.venv/Scripts/python.exe -B iNT/tests/board.py $env:IUWP_SYSROOT --isolated
```
