# Windows x64 builds

Download the ZIP and its adjacent SHA-256 file from a GitHub release or the
`wsapple-windows-x64` Actions artifact. Extract the outer Actions artifact first.
Use PowerShell 7.3 or later on Windows x64.

```powershell
$zip = 'WSApple-windows-x64.zip'
$expected = (Get-Content "$zip.sha256" -Raw).Split(' ')[0]
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Checksum mismatch' }
Expand-Archive $zip ./WSApple
Set-Location ./WSApple
./wsapple.ps1 ios ./iNT/build/hello Windows
```

The sample exits with code 42. Keep the extracted directory layout intact.
Run `./wsapple.ps1 macos` for the WSM self-test. The package excludes Apple
firmware, apps, the optional graphics plugin and the desktop library.

The IPA tools also require Python and Pillow. With uv installed, run these
commands from the extracted directory.

```powershell
uv venv --python 3.13 iNT/.venv
uv pip install --python iNT/.venv/Scripts/python.exe Pillow==13.0.0
./wsapple.ps1 ipa --help
```

## Building and publishing

Pull requests, pushes to main and manual runs build both hosts, run the
firmware-free suites and upload the tested ZIP and checksum. To reproduce
from a source checkout with the build prerequisites in the root README, run
`./build.ps1 -Target All -Test` followed by `./tools/package-windows.ps1`.
The default output directory is `build/dist`.

Pushing a new tag in the form `v1.2.3` runs the same checks and creates a
GitHub release with generated notes and both files. Choose the commit before
tagging. Any matching tag can publish, regardless of branch. Only the release
job receives repository write permission. It verifies the downloaded artifact
and fails if a release already exists for that tag.
