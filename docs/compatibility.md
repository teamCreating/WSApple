# WSUAP compatibility on Windows

[English quick start](../readme.md#quick-start) · [中文快速开始](../README.zh-CN.md#快速开始)

## Can I run iOS apps on Windows?

Start with the [TapLamp IPA walkthrough](../readme.md#run-an-ipa-on-windows) to check your UIKit setup. For other apps, use a trusted, unencrypted ARM64 development IPA and a matching iOS system directory. A successful install alone tells you little about graphics, input or service support.

| Target | What the evidence covers | What remains unverified |
| --- | --- | --- |
| [Phigros 4.2.0 build 5](#phigros-on-windows) | Offline menu navigation and unattended playback | Timing accuracy during play and online features |
| [iOS SpringBoard 24C69](../readme.md#screenshots) | Home Screen, wallpaper and five icons on cold boot 249 | Launching each app and recovery after reboot |
| [macOS graphical login](../wsm/README.md) | Upstream WSM login screen | Desktop interaction and logout in this workspace |

## Phigros on Windows

On Windows x64 with iOS 24C69, three mouse clicks navigated the menus to a song. The instrumented `021bc45` baseline recorded 1,887 frame intervals over 80.039 seconds. Playback received no input. A separate capture showed 光 HD Lv.7 with a score of zero.

This test measures rendering during playback. It cannot establish whether taps register on time. See the [test setup and later runs](ios-frame-profile.md#phigros-idle-playback-on-24c69) and [raw frame intervals](ios-idle-021bc45.csv).

## Is WSUAP an iOS emulator for Windows?

WSUAP translates ARM64 instructions and implements Darwin interfaces in Windows processes. It works at the user-space level. It does not emulate a complete iPhone. The [bundled samples](../readme.md#quick-start) run without firmware, while UIKit apps depend on system resources.

## Can I run macOS apps on Windows?

Try [the macOS command-line example](../readme.md#macos-command-line-tools) with a prepared runtime. Running a command-line tool does not establish support for a particular graphical app.

## Reporting another app

Include the WSUAP commit, host architecture, firmware build, app version, launch mode and the last action that worked. Describe graphics, audio and input separately. Review [service tracing](../iNT/docs/APPLICATION_SERVICES.md) before sharing redacted logs. Leave out firmware, app packages and personal data.
