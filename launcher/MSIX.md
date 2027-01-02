# WSUAP for Windows x64 · MSIX

The Windows workflow builds both distributions through tools/package-wsuap.ps1.
It requires Visual Studio 2026 with MSBuild, Windows SDK and C++ redistributables.
The script stages the same native C++/WinRT executable, XAML and Windows App SDK files as the portable build and adds the portable runtime, PowerShell and notices. The embedded
Python, firmware extractor, GPU components and associated licenses come from
the hash-pinned v0.1.3 archive. Update the archive and digest together when
refreshing these dependencies.

For local signing, pass the output folder and the exact code-signing certificate
thumbprint to tools/sign-wsuap.ps1. The subject must match Package.appxmanifest.in.
On GitHub, only the push signing step receives WSUAP_PFX_BASE64 (encrypted PFX)
and WSUAP_PFX_PASSWORD. Publish only the public CER, MSIX, ZIP and SHA256SUMS.txt.
The original certificate signs v0.1.4. The subsequent Actions certificate has
SHA-256 D5B17EA07EEC898D866937232FE0280B790556E79C30E6337DEEE3DDBB12EBA1.

Windows manages installed files. Packaged updates open the release page.
See [installation and verification](../docs/windows-release.md).
