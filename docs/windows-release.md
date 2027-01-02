# WSUAP for Windows x64

Choose a single package from the release. The portable ZIP contains the launcher,
command-line hosts, embedded Python and runtime. Extract it and start
`WSUAP/build/Launcher/WSUAP.Launcher.exe`. The launcher runs natively with the bundled Windows App SDK. Install PowerShell 7 and the Visual C++ x64 redistributable for portable use.

When upgrading from a managed launcher, extract the first native ZIP into a new folder. The old updater requires managed files that are absent from native releases. Existing profiles and application directories stay in place.

The MSIX includes those runtimes and installs WSUAP in the Start menu.
Only trust a publisher you recognize. Verify the public certificate fingerprint
against the release notes before installing it into Local Machine → Trusted
People. Never add it to Trusted Root Certification Authorities. A changed
certificate requires a new trust decision. Double-click the MSIX to install.

Download SHA256SUMS.txt alongside the files you selected. In PowerShell run

```powershell
foreach ($line in Get-Content ./SHA256SUMS.txt) {
    $hash, $file = $line -split '  ', 2
    if (Test-Path -LiteralPath $file) {
        if ((Get-FileHash -LiteralPath $file).Hash -ne $hash) { throw "Checksum mismatch for $file" }
        Write-Output "Verified $file"
    }
}
```

## Building and publishing

Run `./build.ps1 -Target All -Test` and use the packaging steps in
[the Windows workflow](../.github/workflows/windows.yml). The intermediate
hosts archive is for integration tests and staging only. The
`wsuap-windows-x64` artifact contains the portable ZIP and MSIX. Pull requests
and manual runs build unsigned packages without publishing or signing secrets.

[Latest](https://github.com/teamCreating/WSUAP/releases/latest) always points
to the single rolling snapshot. Main pushes replace its downloads and notes.
Previous Git tags remain available for comparisons. Each build uses
`snapshot-X.Y.Z.N`, using the highest reachable stable tag and the workflow run
number. Older three-part-only launchers need one manual update. A new
`vX.Y.Z` tag publishes a separate stable build without taking Latest. Both list every commit since the last
published GitHub release, including merges. Drafts and bare tags do not count.
