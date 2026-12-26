# Windows x64 iOS startup measurements

Run from the repository root after building the Rust workspace tools, the
iNT test host and the system bridge. Pass the same local inputs to both builds.
Use an application workspace prepared from the same firmware build as the
boot-capable root. Keep host-specific DLLs beside each executable.

```powershell
$common = @('--workspace', $workspace, '--boot-root', $system,
    '--calculator', $calculator, '--filemanager', $filemanager, '--repeat', '3')
$py = 'iNT/.venv/Scripts/python.exe'
& $py -B integration/ios_startup.py @common --host $oldHost --tool $oldTool --output before.json
& $py -B integration/ios_startup.py @common --host $newHost --tool $newTool --output after.json --baseline before.json
```

Select stages with `--groups verify app boot`. The comparison prints the percent
change of each median. Negative values are faster. Add `--max-regression-pct N`
to fail a run when a median grows by more than N percent. Use separate output
paths. A failed measurement has `complete: false` and cannot be a baseline.
Run the offline parser and comparison tests with
`./test.ps1 -Suite Phase5Infra -Case phase5-startup`.

- **verify_ms** times the full CLI invocation including process creation and JSON
  output. A new workspace window runs the same inventory check. The standalone
  boot collector takes a system root directly.
- **images_ms** measures collector start to the last observed target image
  (SpringBoard and backboardd). The observer polls worker logs at 50 ms intervals.
  Both images and launchd must pass the existing collector checks. The default
  observation budget is 60 seconds and three billion instructions. Budget exits
  are recorded explicitly and count only for the image milestone. This check
  does not assert service readiness, a panel frame or a completed boot.
- **guest_ms** uses the Unicorn execution clock through the first guest UIKit
  submission on a private desktop. The translation and interrupt counters are
  included in guest time. **visible_ms** starts before native process creation
  and also waits for a nonuniform client after submission. Neither metric includes
  installation, desktop setup, shell activation or firmware verification.

Each trial starts a new process and a fresh data directory. The Windows file
cache is left intact. Keep the machine idle, record background workload and
repeat with reversed order before attributing small differences to a change.
