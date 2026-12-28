# System Mode IPA Queue Protocol (`system-ipa`)

`iNT/tools/system_ipa.py` (dispatched through `./wsapple.ps1 system-ipa`) provides the Windows-to-System-Mode IPA install, uninstall, status, recovery, and confirmation queue.

Standalone app library records (`%LOCALAPPDATA%\iUWP\Apps`) are **never** treated as System Mode installation credentials.

## Storage & Locking

All state lives strictly under the target environment's `--system-data` volume:

```
<system-data>/iUWP/ipa-queue/
  environment.json      # schema=1, env_id, canonical data_root
  queue.json            # atomic state: jobs{}, installed_apps{}
  session.json          # optional active session marker {env_id, session_id, pid, mode}
  .queue.lock           # exclusive OS lock for queue transactions
  staging/
    <request_id>.ipa    # SHA-256-verified staged package while pending/installing
    tmp-<request_id>-*  # temporary unpack workspace cleaned on ack/failure/recovery
```

- **Queue lock**: `.queue.lock` uses non-blocking OS locking (`msvcrt.locking` on Windows, `fcntl.flock` on POSIX) with a bounded retry loop so host CLI and running System Mode workers coordinate safely.
- **Session lock compatibility**: `volume_lock_path(system_data)` matches `iNT/tests/phase5a.py::_volume_lock_path` byte-for-byte. `session_status()` probes that lock non-blockingly and checks `session.json` PID liveness to distinguish:
  - `hot-install`: active running System Mode session (live `session.json` PID or held phase5a volume lock).
  - `offline-import`: shutdown environment; installs remain `pending-install` until next boot confirms registration.
- **Atomic writes**: Every JSON state file is written to a sibling temp file, `fsync()`ed, and committed with `os.replace()`.

## Environment Binding & Preflight

- `environment.json` binds `env_id` to the canonical `realpath` of `--system-data`. Mismatched `--env-id` or copied queue directories fail closed before staging.
- Preflight reuses `iNT/tools/ipa.py` and `ipa_preflight.py` checks (archive budget, single `Payload/*.app`, `Info.plist`, unencrypted ARM64 Mach-O, `LC_CODE_SIGNATURE` bounds and informational entitlement hints, Windows path components, `spawn_helper_path` rules) and additionally rejects any symlink, reparse point, hardlink, drive-qualified path, traversal, duplicate Windows path, or non-regular member before staging.
- Malformed or cross-environment requests are rejected without mutating `staging/` or `queue.json`.

## State Machine

```
Install:   pending-install -> installing -> installed   (requires --ls-registered + --ls-registration-id)
                                         -> failed      (stage: preflight | system-rejected | registration | icon-refresh)
           pending-install -> cancelled

Uninstall: pending-uninstall -> uninstalling -> uninstalled  (requires --ls-unregistered)
                                             -> failed       (stage: preflight | system-rejected | registration | icon-refresh)
           pending-uninstall -> cancelled
```

- **Explicit registration gate**: `ack --result installed` rejects calls without both `--ls-registered` and a non-empty `--ls-registration-id`.
- **Idempotency & icon deduplication**: Install request IDs are deterministic over `(env_id, bundle_id, package_sha256)`. `installed_apps` is keyed strictly by `bundle_id` with `icon_slot == bundle_id`, preventing duplicate entries or icons on retries.
- **Crash recovery**: `recover` (and `process-next`) detects dead-owner `installing`/`uninstalling` jobs, deletes staged `tmp-<request_id>-*` directories and orphaned temp folders without touching `installed_apps` or guest user data, and returns intact packages to `pending-*` (or marks corrupt/exhausted jobs `failed` with stage `system-rejected`).
- **Uninstall**: Only bundles present in `installed_apps` for the target environment can be enqueued for uninstall; guest user data is preserved (`user_data_preserved: true`).

## CLI Commands

```powershell
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] init
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] session-start [--pid <pid>] [--mode boot]
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] session-stop [--session-id <id>]
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] enqueue-install [--expected-id <bundle>] <ipa>
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] enqueue-uninstall <bundle-id>
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] status [--request-id <id> | --bundle-id <id>]
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] list
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] cancel <request-id>
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] process-next [--worker-pid <pid>] [--session-id <id>]
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] recover [--force]
./wsapple.ps1 system-ipa --system-data <path> [--env-id <id>] ack <request-id> --result <installed|uninstalled|failed> [...]
```

Every command emits structured JSON on stdout (`{"ok": true|false, ...}`). Rejections exit with status `1` and include `"stage"`.
