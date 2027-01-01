#requires -Version 7.4
param(
    [Parameter(Mandatory)][string]$Tag,
    [Parameter(Mandatory)][string]$RuntimeZip,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$DependencyCache = $env:RUNNER_TEMP,
    [string]$LauncherDirectory = "$PSScriptRoot/../build/Launcher"
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
if ($Tag -cnotmatch '^(?:v|snapshot-)([0-9]+\.[0-9]+\.[0-9]+(?:\.[0-9]+)?)$') { throw 'Invalid tag' }
$version = [version]$Matches[1]
$identity = if ($version.Revision -lt 0) { "$version.0" } else { "$version" }
$root = (Resolve-Path "$PSScriptRoot/..").Path
$out = [IO.Directory]::CreateDirectory($OutputDirectory).FullName
$work = [IO.Directory]::CreateTempSubdirectory('wsuap-').FullName
$base = "$out/WSUAP-$Tag-windows-x64"
$sdk = (Get-ChildItem "${env:ProgramFiles(x86)}/Windows Kits/10/bin/*/x64/makeappx.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1).DirectoryName
$vs = & "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe" -latest -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
function Get-VerifiedArchive($Name, $Url, $Digest) {
    if (!$DependencyCache) { $DependencyCache = $work }
    $path = Join-Path $DependencyCache $Name
    if (!(Test-Path -LiteralPath $path)) { Invoke-WebRequest $Url -OutFile $path }
    if ((Get-FileHash $path).Hash -ne $Digest) { throw "Checksum mismatch for $Name" }
    $path
}
try {
    $src = "$work/src"
    [void][IO.Directory]::CreateDirectory("$src/launcher/Assets")
    Copy-Item "$root/launcher/*" "$src/launcher" -Recurse -Exclude obj,bin,Assets
    Copy-Item "$root/docs/images" "$src/docs/images" -Recurse
    & "$src/launcher/icons.ps1"
    [xml]$manifest = Get-Content "$src/launcher/Package.appxmanifest.in" -Raw
    $manifest.Package.Identity.Version = $identity
    $manifest.Save("$src/launcher/Package.appxmanifest")
    $logo = [Drawing.Bitmap]::FromFile("$src/docs/images/wsuap-logo.png")
    foreach ($size in 44,50,150) {
        $name = if ($size -eq 50) { 'StoreLogo' } else { "Square${size}x${size}Logo" }
        $bitmap = [Drawing.Bitmap]::new($logo,$size,$size)
        $bitmap.Save("$src/launcher/Assets/$name.png",[Drawing.Imaging.ImageFormat]::Png)
        $bitmap.Dispose()
    }
    $logo.Dispose()
    $project = "$src/launcher/WSUAP.Launcher.csproj"
    [xml]$xml = Get-Content $project -Raw
    $xml.Project.PropertyGroup.WindowsPackageType = 'MSIX'
    $xml.Project.PropertyGroup.MsixTaskAssemblyLocation.InnerText = '$(PkgMicrosoft_Windows_SDK_BuildTools_MSIX)\tools\net472\'
    $xml.Project.PropertyGroup.SelectSingleNode('MsixTaskAssemblyLocation').RemoveAttribute('Condition')
    $content = $xml.CreateElement('Content')
    $content.SetAttribute('Include','Assets/*.png')
    [void]$xml.Project.ItemGroup.AppendChild($content)
    $xml.Save($project)
    & "$vs/MSBuild/Current/Bin/amd64/MSBuild.exe" $project /restore /t:Rebuild /v:minimal "/p:Version=$version" /p:Platform=x64 /p:Configuration=Release /p:SelfContained=true /p:AppxPackageSigningEnabled=false /p:GenerateAppxPackageOnBuild=true /p:AppxBundle=Never /p:AppxAutoIncrementPackageRevision=false /p:UapAppxPackageBuildMode=SideloadOnly
    $app = "$work/app"
    $package = Get-ChildItem "$src/build/Launcher/AppPackages" -Recurse -Filter *.msix
    & "$sdk/makeappx.exe" unpack /p $package.FullName /d $app /o | Out-Null
    # Use the same C++/WinRT application host as the portable installation.
    Copy-Item "$LauncherDirectory/WSUAP.Launcher.exe" "$app/WSUAP.Launcher.exe" -Force
    Remove-Item -LiteralPath "$app/AppxBlockMap.xml"

    # Reuse only the redistributable dependencies from the last complete release.
    $seed = Get-VerifiedArchive 'WSUAP-v0.1.3-windows-x64.zip' 'https://github.com/teamCreating/WSUAP/releases/download/v0.1.3/WSUAP-v0.1.3-windows-x64.zip' 'E18F223C970EF769953FF43680329BA6254561E2AB56FF13B318E1396CCB32AF'
    $shell = Get-VerifiedArchive 'PowerShell-7.6.11-win-x64.zip' 'https://github.com/PowerShell/PowerShell/releases/download/v7.6.11/PowerShell-7.6.11-win-x64.zip' '6be9b24d7675e053209e4c7a388f01524d95c8eb083523b45ee40523d91a463a'
    $portable = "$work/portable/WSUAP"
    [IO.Compression.ZipFile]::ExtractToDirectory($seed,"$work/deps")
    [IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path $RuntimeZip).Path,$portable)
    $deps = "$work/deps/WSUAP"
    foreach ($file in 'licenses','source','iNT/.venv','iNT/build/iuwp-firmware.exe','iNT/build/wsm_reims.dll','iNT/build/Runtime/System') {
        Copy-Item "$deps/$file" "$portable/$file" -Recurse
    }
    $files = @('launcher/install.ps1','launcher/README.md','docs/ios-system-mode.md','iNT/docs/SECURITY_MODEL.md',
        'iNT/tools/system_ipa.py','iNT/tools/coreml.py','iNT/tools/system_coreml.py','iNT/tools/firmware/phase5a_services.py',
        'iNT/tests/idroid_services.py','iNT/tests/phase5a.py','iNT/tests/poster_cache.py','iNT/tests/userspace.py',
        'iNT/third_party/idroid/ios-disabled.txt','iNT/third_party/idroid/ios-launchd.json')
    $files += Get-ChildItem "$root/iNT/tools/firmware/*.paths" | ForEach-Object { "iNT/tools/firmware/$($_.Name)" }
    foreach ($file in $files) {
        [void][IO.Directory]::CreateDirectory((Split-Path "$portable/$file"))
        Copy-Item "$root/$file" "$portable/$file"
    }
    $revision = git -C $root rev-parse HEAD
    $notices = Get-Content "$deps/THIRD-PARTY.txt" -Raw
    $notices = "WSUAP $Tag · https://github.com/teamCreating/WSUAP/tree/$revision`nBundled Python, firmware extractor, GPU bridge and system GPU bundle from v0.1.3.`n" + $notices.Substring($notices.IndexOf('iNT, iDroid'))
    Set-Content "$portable/THIRD-PARTY.txt" $notices
    foreach ($item in Get-ChildItem $portable -Force) {
        Copy-Item $item.FullName $app -Recurse -Force
    }
    [void][IO.Directory]::CreateDirectory("$portable/build")
    Copy-Item $LauncherDirectory "$portable/build/Launcher" -Recurse -Exclude *.pdb
    $assembly = [Reflection.AssemblyName]::GetAssemblyName("$portable/build/Launcher/WSUAP.Launcher.dll")
    if ($assembly.Version.ToString() -ne $identity) { throw 'Launcher version mismatch' }
    & "$portable/iNT/.venv/Scripts/python.exe" -B "$portable/iNT/tools/ipa.py" --help | Out-Null
    [IO.Compression.ZipFile]::CreateFromDirectory("$work/portable","$base.zip")
    [IO.Compression.ZipFile]::ExtractToDirectory($shell,"$app/PowerShell")
    $crt = Get-ChildItem "$vs/VC/Redist/MSVC/*/x64/Microsoft.VC*.CRT" -Directory | Sort-Object FullName | Select-Object -Last 1
    foreach ($dir in '.', 'PowerShell','iNT/build','iNT/.venv/Scripts','wsm/target/release') {
        Copy-Item "$($crt.FullName)/*.dll" "$app/$dir" -Force
    }
    $runtime = ((Get-Content "$app/WSUAP.Launcher.runtimeconfig.json" -Raw | ConvertFrom-Json).runtimeOptions.includedFrameworks | Where-Object name -eq "Microsoft.NETCore.App").version
    $nuget = if ($env:NUGET_PACKAGES) { $env:NUGET_PACKAGES } else { "$HOME/.nuget/packages" }
    Copy-Item "$nuget/microsoft.netcore.app.runtime.win-x64/$runtime/*.txt" "$app/licenses" -Force
    Add-Content "$app/THIRD-PARTY.txt" "MSIX includes .NET $runtime, PowerShell (see PowerShell/), and Visual C++ redistributables."
    if (([xml](Get-Content "$app/AppxManifest.xml" -Raw)).Package.Identity.Version -ne $identity) { throw 'MSIX version mismatch' }
    & "$sdk/makeappx.exe" pack /d $app /p "$base.msix" /o | Select-Object -Last 5
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
