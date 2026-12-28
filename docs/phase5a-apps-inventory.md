# Phase 5A Built-in Apps Inventory & Signing Policy (E1/E2)

2026-12-28 | Source baseline: `b6712f1` | Firmware: iPhone OS `27.3` (`24C69`, `BuildID 8177CF1A-F52F-11F1-988C-18611F953E20`)

This document records the verified inventory of the 5 target built-in apps (**Preferences**, **MobilePhone**, **Safari**, **Photos**, **Notes**) plus 2 policy reference apps (**Setup**, **Spotlight**) across all 32 firmware/bundle directories under `C:\Users\ben_l\Documents\Coding\iUWP\build\` matching `full5a-*`, `phase5a-*`, or `regression-*`, compared against `iNT/tools/firmware/phase5a.paths`.

All facts below were read directly from the unmodified firmware directories. No binaries were fabricated or modified.

- Canonical full bundle directory: `full5a-bundles-24C69` (identical app bundle contents in `regression-24C69-extensions05`).
- `StaticTrustCache`: 92,545 bytes, 3,854 entries, SHA-384 `eccc7c0cc627815038c10c095e141efc638e53a2f7d47cb79a7bd7657b476db004ae6fcb0ad4ef95c91367f1cd55cdc1` (matches `BootTrust::matchesSystemLaunchProfile()` in `iNT/src/security/boot_signing.hpp`).
- All present Mach-O executables below are `arm64e` (`magic=0xfeedfacf`, `cputype=0x100000c`, `cpusubtype=0x80000002`, `filetype=2`).

## 1. App Inventory (`full5a-bundles-24C69`)

| App | Bundle Path | Status | Bundle ID | Executable (size) | Version / Build | `DTPlatformBuild` | Files / Bytes | Extensions | Signing & Trust (`hashType, flags, cat`) | Policy Status |
| --- | --- | --- | --- | --- | --- | --- | ---: | ---: | --- | --- |
| **Preferences** | `Applications/Preferences.app` | Present (executable + resources) | `com.apple.Preferences` | `Preferences` (2,123,840 B) | `1.0` / `2027.2.5` | `''` | 15 / 4,427,718 B | 1 (`.appex`) | CDHash `e5b6df2b04ac25eccf8740bf0feae616377d3eb8`, `cd_ver=0x20400`, `cd_flags=0x2`, trust `(2, 0, 14)` | **Allowed** in `systemApplications[]` (`no-sandbox`, `no-container`, `system-container`) |
| **MobilePhone** | `Applications/MobilePhone.app` | Present (executable + resources) | `com.apple.mobilephone` | `MobilePhone` (7,028,000 B) | `36` / `36` | `24C57` | 28 / 11,397,018 B | 3 (`.appex`) | CDHash `986b051b1a983c4e5699e80e82c1280835ba016a`, `cd_ver=0x20400`, `cd_flags=0x2`, trust `(2, 0, 14)` | **Fail-closed** (excluded; `container-required=True`, see Section 5) |
| **Safari** | `System/Library/AppPlaceholders/MobileSafari.app` | **Placeholder only** (no executable) | `com.apple.mobilesafari` | Expected `MobileSafari` (**MISSING**) | `27.3` / `8626.1.17.10.7` | `24C63` | 5 / 1,738,517 B | 0 | No Mach-O, no `_CodeSignature` | Cannot launch (binary missing) |
| **Photos** | `System/Library/AppPlaceholders/Photos.app` | **Placeholder only** (no executable) | `com.apple.mobileslideshow` | Expected `Photos` (**MISSING**) | `1.0` / `922.0.105` | `24C55` | 5 / 2,573,045 B | 0 | No Mach-O, no `_CodeSignature` | Cannot launch (binary missing) |
| **Notes** | `System/Library/AppPlaceholders/MobileNotes.app` | **Placeholder only** (no executable) | `com.apple.mobilenotes` | Expected `MobileNotes` (**MISSING**) | `2.13` / `3001.60.10` | `''` | 5 / 623,819 B | 0 | No Mach-O, no `_CodeSignature` | Cannot launch (binary missing) |
| *Setup (ref)* | `Applications/Setup.app` | Present (executable + resources) | `com.apple.purplebuddy` | `Setup` (4,572,224 B) | `1.0.0` / `1.0` | `24C56` | 155 | — | CDHash `02fccca07c142a27584df32112558b05290b2551`, `cd_ver=0x20400`, `cd_flags=0x2`, trust `(2, 0, 14)` | **Allowed** in `systemApplications[]` (`no-sandbox`, `system-container`) |
| *Spotlight (ref)* | `Applications/Spotlight.app` | Present (executable + resources) | `com.apple.Spotlight` | `Spotlight` (129,504 B) | `1.0` / `250.3.3` | `''` | 9 | — | Signed, `SBAppTags=['hidden']` | **Rejected** (must never inherit Setup/Preferences policy) |

Notes:
- All 5 target apps list `MinimumOSVersion = '27.3'` and `UIDeviceFamily = [1, 2]`.
- `MobilePhone` declares `SBAppTags = ['any-telephony']`.
- `System/Library/CoreServices/PhotosViewService.app` (4 files) exists separately, but there is no `Photos.app` executable anywhere in the scanned build directories.
- Each placeholder bundle contains exactly 5 files: icon PNG (`AppIcon60x60@2x.png` or `AppIconUpdated60x60@2x.png`), `Assets.car`, `Info.plist`, `InfoPlist.loctable`, and `PlaceholderEntitlements.plist`.

## 2. Entitlements Summary

| App | Source | Key Count | XML / DER Size | Sandbox / Container Entitlements |
| --- | --- | ---: | ---: | --- |
| **Setup** (ref) | Embedded XML + DER | 293 | 27,887 B / 19,188 B (exact key match) | `application-identifier='com.apple.purplebuddy'`, `no-sandbox=True`, `system-container=True` |
| **Preferences** | Embedded XML + DER | 775 | 83,134 B / 57,739 B | `application-identifier='com.apple.Preferences'`, `no-sandbox=True`, `no-container=True`, `system-container=True` |
| **MobilePhone** | Embedded XML + DER | 141 | 16,426 B / 10,963 B (DER v1, exact key match) | `application-identifier='com.apple.mobilephone'`, **`container-required=True`**, `system-application=True`; **NO** `no-sandbox`, `no-container`, or `system-container` |
| **MobileSafari** | `PlaceholderEntitlements.plist` | 202 | 24,364 B | `application-identifier='com.apple.mobilesafari'`, `container-required=True`, `system-application=True` |
| **Photos** | `PlaceholderEntitlements.plist` | 205 | 24,483 B | `application-identifier='com.apple.mobileslideshow'`, `no-container=True`, `system-application=True`, `com.apple.private.sandbox.profile:embedded='MobileSlideShow'` |
| **MobileNotes** | `PlaceholderEntitlements.plist` | 139 | 15,501 B | `application-identifier='com.apple.mobilenotes'`, `container-required=True`, `system-application=True` |

`MobilePhone` special slots in `CodeDirectory`: slots `{1, 2, 3, 5, 7}` populated; launch-constraint slots `{8, 9, 10}` absent (`EmbeddedLaunchPolicy::none`).

Additional notable `MobilePhone` entitlements:
- `com.apple.security.application-groups`: `group.com.apple.SuggestedImage.SharedSecureContainer`, `group.com.apple.ManagedSettings`, `group.com.apple.tipsnext`, `group.com.apple.reminders`, `group.com.apple.FaceTime`
- `com.apple.private.security.storage.*`: `CallHistory`, `MessagesMetaData`, `Photos`, `Voicemail`
- Telephony / CallKit / Voicemail: `com.apple.CommCenter.fine-grained`, `com.apple.telephonyutilities.callservicesd`, `com.apple.CallKit.call-directory`, `com.apple.visualvoicemail.client`, `com.apple.private.CallHistory.read-write`
- `com.apple.security.exception.mach-lookup.global-name` includes `com.apple.telephonyutilities.callservicesdaemon.*`, `com.apple.voicemail.vmd`, `com.apple.CallHistorySyncHelper`, `com.apple.CellularPlanDaemon.xpc`

## 3. Extensions Inside Present App Bundles (`full5a-bundles-24C69`)

| Parent App | Extension Path | Bundle ID | Extension Point | Binary Size | CDHash | Trust (`ht, fl, cat`) | XML / DER Keys |
| --- | --- | --- | --- | ---: | --- | --- | ---: |
| Preferences | `PlugIns/SettingsImportExtension.appex` | `com.apple.Preferences.SettingsImportExtension` | `com.apple.spotlight.index` (`NSExtension`) | 73,744 B | (signed, `_CodeSignature` present) | — | `app-sandbox=True` |
| MobilePhone | `Extensions/PhoneFocus.appex` | `com.apple.mobilephone.PhoneFocus` | `com.apple.appintents-extension` (`EXAppExtensionAttributes`) | 146,336 B | `426c92571995db4cc343ed107ae97abbc55f6783` | `(2, 0, 4)` | 4 (660 B / 307 B) |
| MobilePhone | `PlugIns/SpotlightIndexExtension.appex` | `com.apple.mobilephone.SpotlightIndexExtension` | `com.apple.spotlight.index` (`NSExtension`) | 77,552 B | `1867b246c89300c614631ba324970219af9bb99f` | `(2, 0, 4)` | 7 (790 B / 450 B) |
| MobilePhone | `PlugIns/VoicemailMessageNotificationExtension.appex` | `com.apple.mobilephone.extension.VoicemailMessageNotificationExtension` | `com.apple.usernotifications.content-extension` (`NSExtension`) | 704,560 B | `bf5e18f1d47745087d9b930f990611c47e555ff9` | `(2, 0, 4)` | 9 (1,018 B / 572 B) |

## 4. Variant Matrix Across All 32 Build Directories

| Bundle | Variant | Files / Bytes | Differences vs `full5a-bundles-24C69` | Directories |
| --- | --- | ---: | --- | --- |
| `Applications/Preferences.app` | V1 (full) | 15 / 4,427,718 B | Canonical | `full5a-bundles-24C69`, `regression-24C69-extensions05` |
| `Applications/Preferences.app` | V0 | 13 / 4,424,047 B | Missing `SettingsImportExtension.appex/{Info.plist,_CodeSignature/CodeResources}` | `full5a-24C69` |
| `Applications/Preferences.app` | V3 | 12 / 4,350,303 B | Missing `SettingsImportExtension.appex` (all 3 files) | `phase5a-home4-root-24C69`, `regression-24C69-{audio11,battery06,daemons08,energy04,modes12,powerd,powerlog}` |
| `Applications/Preferences.app` | V2 | 11 / 4,347,533 B | Missing `SettingsImportExtension.appex` + `_CodeSignature/CodeResources` | 17 dirs (`phase5a-{bkhid,collation,cover,daemons,dock-root-2244,extended,fonts,icons,mcm,mobile,pkd-root-2334,pkd2-root-2007,resources3,search,setup,status,wp}-24C69`) |
| `Applications/Preferences.app` | V4 | 0 / 0 B | Empty directory | `phase5a-preferences-24C69` |
| `Applications/MobilePhone.app` | V1 (full) | 28 / 11,397,018 B | Canonical | `full5a-bundles-24C69`, `regression-24C69-extensions05` |
| `Applications/MobilePhone.app` | V0 | 22 / 11,386,187 B | Missing `Info.plist` + `_CodeSignature/CodeResources` for all 3 `.appex` bundles | `full5a-24C69` |
| `Applications/MobilePhone.app` | V3 | 19 / 10,457,739 B | Missing all 3 `.appex` bundles (9 files) | `phase5a-home4-root-24C69`, `regression-24C69-{audio11,battery06,daemons08,energy04,modes12,powerd,powerlog}` |
| `Applications/MobilePhone.app` | V2 | 18 / 10,454,660 B | Missing all 3 `.appex` bundles + `_CodeSignature/CodeResources` | `phase5a-dock-extra-24C69-2232`, `phase5a-dock-root-24C69-2244`, `phase5a-pkd-root-24C69-2334`, `phase5a-pkd2-root-24C69-2007` |
| `AppPlaceholders/{MobileSafari,Photos,MobileNotes}.app` | V0 (only) | 5 each | Identical across all 15 dirs containing them | `full5a-24C69`, `full5a-bundles-24C69`, `phase5a-{dock-extra,dock-root,home4-root,pkd-root,pkd2-root}*`, all 8 `regression-24C69-*` |

No real executables for `MobileSafari.app`, `Photos.app`, or `MobileNotes.app` were found in any directory under `C:\Users\ben_l\Documents\Coding\iUWP\build\`.

## 5. `iNT/tools/firmware/phase5a.paths` Gaps & Missing Pieces

1. **Safari / Photos / Notes binaries absent**: `phase5a.paths` lists only `System/Library/AppPlaceholders/{MobileNotes,MobileSafari,Photos}.app` (lines 59, 61, 66). Real `.app` executables are not present in the local firmware extracts.
2. **Stale `en.lproj` entry**: `phase5a.paths` line 157 lists `Applications/Preferences.app/en.lproj`, which does **not** exist in `full5a-bundles-24C69` (localization is stored in `.loctable` files).
3. **Omitted `.appex` bundles**: `phase5a.paths` lists `Applications/Preferences.app` and `Applications/MobilePhone.app` (plus their `_CodeSignature` directories at lines 206, 209), but does not explicitly list `PlugIns/*.appex` or `Extensions/*.appex` subdirectories.
4. **Omitted telephony daemons for `MobilePhone`**: `full5a-bundles-24C69` contains the executables below, but none are listed in `phase5a.paths` (and only `CommCenter` appears in `proxyRoles[]` in `boot_signing.hpp`):
   - `/System/Library/Frameworks/CoreTelephony.framework/Support/CommCenter` (40,687,680 B; LaunchDaemon `com.apple.CommCenter.plist`, `com.apple.CommCenter-noncellular.plist`)
   - `/System/Library/PrivateFrameworks/TelephonyUtilities.framework/callservicesd` (8,793,264 B; `com.apple.telephonyutilities.callservicesd.plist`)
   - `/System/Library/PrivateFrameworks/VisualVoicemail.framework/vmd` (`com.apple.voicemail.vmd.plist`)
   - `/System/Library/PrivateFrameworks/CallHistory.framework/Support/callhistoryd` (77,376 B; `com.apple.callhistoryd.plist`)
   - `/System/Library/PrivateFrameworks/CallHistory.framework/Support/CallHistorySyncHelper` (581,664 B)
   - `/System/Library/PrivateFrameworks/CallIntelligence.framework/callintelligenced` (`com.apple.callintelligenced.plist`)

## 6. E2 Decision: Keep `MobilePhone` Fail-Closed

`MobilePhone` (`com.apple.mobilephone`, CDHash `986b051b1a983c4e5699e80e82c1280835ba016a`, category 14) is **not** added to `systemApplications[]` in `iNT/src/security/boot_signing.hpp`. Behavior remains strictly fail-closed, covered by negative regression checks in `iNT/tests/codesign.cpp`.

Exact technical blockers preventing safe enablement today:

1. **Missing `container-required` enforcement in spawn flow**:
   - Unlike `Setup` and `Preferences` (`no-sandbox=True` + `system-container=True`), `MobilePhone` requires a sandboxed data container (`com.apple.private.security.container-required=True` in both XML and DER entitlements).
   - `checkApplicationContainer()` (`iNT/src/darwin/process.hpp:1140`) currently returns `{0}` when `policy.container.empty()` (permitting `HOME=/var/mobile` with no app container), and runs *before* `system_process.hpp:1116` parses the target Mach-O's DER entitlements.
   - `system_process.hpp:1121` also accepts an empty `policy.signingIdentifier`, and `runSystemProcess()` (`iNT/src/main.cpp:75`) re-validates `allowsSystemApplication()` without container or AMFI constraint context.
   - Adding `MobilePhone` to `systemApplications[]` without updating `process.hpp`/`system_process.hpp`/`main.cpp` to require a non-empty UUID data container matching `MCMMetadataIdentifier="com.apple.mobilephone"` (`MCMMetadataContentClass=2`) and a non-empty AMFI `signing-identifier` would weaken its sandbox/container contract.
2. **Unmodeled app-group & storage entitlements**: `MobilePhone` requires 5 `com.apple.security.application-groups` and 4 `com.apple.private.security.storage.*` grants (`CallHistory`, `MessagesMetaData`, `Photos`, `Voicemail`), none of which are validated by `application_container.hpp`.
3. **Missing runtime dependencies & live spawn trace**: Required telephony/voicemail/call-history daemons are absent from `phase5a.paths` (and `proxyRoles[]`, except `CommCenter`). In `build/phase5a-all-106`, `lsd` had not finished indexing and SpringBoard never attempted to launch `MobilePhone`, so no real `posix_spawn` attribute/MAC-extension trace exists yet to verify the launch shape.

### Prerequisites to Enable `MobilePhone` Safely

1. Extend `boot_signing.hpp`, `process.hpp`, `system_process.hpp`, and `main.cpp` so `container-required` entries strictly reject empty `policy.container`, empty `policy.signingIdentifier`, or mismatched `MCMMetadataIdentifier` / `MCMMetadataContentClass != 2`.
2. Model/validate the required app-group and private storage container entitlements (or explicitly verify which ones block startup).
3. Add required telephony daemons/frameworks (`callservicesd`, `vmd`, `callhistoryd`, `CommCenter`, etc.) to `phase5a.paths` and `proxyRoles[]` as verified from 24C69 plists and signatures.
4. Capture a real `posix_spawn` trace when SpringBoard launches `MobilePhone` after `lsd` completes indexing.

## 7. IPSW `staged_system_apps` Breakthrough (2026-12-28)

Direct read-only probe of local `build\manager-full-ipsw-c4b0b45\iPhone14,7_27.3_24C69_Restore.ipsw` (`OS`, `141-80802-101.dmg.aea`) via `iNT/build/iuwp-firmware.exe` found **50 real app bundles** under `private/var/staged_system_apps/`, including **MobileSafari**, **Photos**, and **MobileNotes** (all three previously thought missing because `full5a-bundles-24C69` only extracted `AppPlaceholders/`). Extracted read-only into `build\staged-apps-24C69` (23.72 MB, gitignored):

| App | Bundle ID | Exe (size, `arm64e`) | Version / Build | CDHash (`ht=2`, `cd_flags=0x2`) | Trust `(ht, fl, cat)` | XML / DER Ents | Extensions | Container / Sandbox |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **MobileSafari** | `com.apple.mobilesafari` | `MobileSafari` (95,632 B) | `27.3` / `8626.1.17.10.7` | `9448b15e1bdf9f158f82128daa880a3e20a2a1cd` | `(2, 0, 16)` | 202 keys / 17,785 B DER | 5 `.appex` + 1 `.xpc` | `container-required=True`, `system-application=True` |
| **Photos** | `com.apple.mobileslideshow` | `Photos` (589,280 B) | `1.0` / `922.0.105` | `58498bc5294712ae390b3f6007deaa4b3e836aaf` | `(2, 0, 16)` | 205 keys / 18,135 B DER | 4 `.appex` | `no-container=True`, `system-application=True`, `sandbox.profile:embedded='MobileSlideShow'` |
| **MobileNotes** | `com.apple.mobilenotes` | `MobileNotes` (8,657,952 B) | `2.13` / `3001.60.10` | `5afbcc5fa936e76ec87d71f79514b5fdf32f425c` | `(2, 0, 16)` | 139 keys / 11,518 B DER | 7 `.appex` | `container-required=True`, `system-application=True` |

All three main binaries are **constraint category `16`** (vs `14` for `Setup`/`Preferences`/`MobilePhone`). Therefore **7 of 8** Phase 5A target apps exist locally on disk; only **`交路查询` (`moe.railway.ios`)** IPA is absent locally.

## 8. E2 Status Update (`64d8127`)

Safe `container-required` system-application support for `MobilePhone` (`com.apple.mobilephone`, CDHash `986b051b1a983c4e5699e80e82c1280835ba016a`, category 14, canonical DER `container-required=0x01:ff`) has been implemented across `boot_signing.hpp`, `process.hpp`, `system_process.hpp`, and `main.cpp`. Empty `policy.container`, empty/mismatched `policy.signingIdentifier`, wrong `MCMMetadataContentClass`, `Spotlight`, and unverified category-14 images remain strictly rejected. App-group and private storage grants (`CallHistory`, `MessagesMetaData`, `Photos`, `Voicemail`) and telephony daemons remain tracked follow-ups.
