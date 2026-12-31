# WSUAP for Windows x64 · MSIX

The MSIX is a full-trust desktop application. Its package identity is stable across updates. The launcher checks for releases but opens the release page for installation because Windows manages the installed files. The portable ZIP updater remains available for unpackaged installations.

## Rebuilding the 0.1.3 layout

1. Start from a clean staging copy of the launcher, docs/images and the matching full portable ZIP. Run launcher/icons.ps1. Copy Package.appxmanifest.in to Package.appxmanifest, updating the identity version and publisher for the signing certificate. Generate Assets/StoreLogo.png (50 px), Square44x44Logo.png and Square150x150Logo.png from docs/images/wsuap-logo.png. In the staged csproj set WindowsPackageType to MSIX and include Assets/*.png as Content.
2. Use Visual Studio MSBuild with /restore /t:Rebuild /p:Version=0.1.3 /p:Platform=x64 /p:Configuration=Release /p:SelfContained=true /p:AppxPackageSigningEnabled=false /p:GenerateAppxPackageOnBuild=true /p:AppxBundle=Never /p:AppxAutoIncrementPackageRevision=false /p:UapAppxPackageBuildMode=SideloadOnly. Set MsixTaskAssemblyLocation to the Microsoft.Windows.SDK.BuildTools.MSIX package's tools/net472/ directory.
3. Unpack the generated launcher MSIX with MakeAppx. Omit its generated AppxBlockMap.xml. Copy iNT, launcher, docs, licenses, source, THIRD-PARTY.txt and wsapple.ps1 from the portable WSUAP folder into the package root. Include the .NET runtime notices from Microsoft.NETCore.App.Runtime.win-x64 and update THIRD-PARTY.txt for the bundled runtimes.
4. Extract the official PowerShell 7.6.11 win-x64 ZIP into PowerShell/ with its notices. Release archive SHA-256 is 6be9b24d7675e053209e4c7a388f01524d95c8eb083523b45ee40523d91a463a. Deploy the licensed Visual C++ x64 CRT redistributable DLLs beside the launcher, PowerShell, iNT/build and iNT/.venv/Scripts executables.
5. Use MakeAppx pack, then SignTool sign /fd SHA256 with the matching code-signing certificate. Distribute only the public CER. Check the publisher, signature, payload hashes and Start menu activation before publishing. The versioned release notes describe the trust step for self-signed builds.
