#requires -Version 7.3
param([Parameter(Mandatory)][version]$Version)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
. "$root/tools/wsm/dynarmic.ps1"
Initialize-WsmBuildTools
$env:LIB = ($env:LIB.Split(";") | Where-Object { $_ -and (Test-Path -LiteralPath $_) }) -join ";"
$deps = [IO.Directory]::CreateDirectory("$root/build/LauncherDeps").FullName
function Get-LauncherSource([string]$Name,[string]$Url,[string]$Hash) {
    if (!(Test-Path -LiteralPath $Name)) {
        Invoke-WebRequest -Uri $Url -OutFile "$Name.part" -MaximumRetryCount 3
        if ((Get-FileHash "$Name.part").Hash -ne $Hash) { throw "Bad download for $Name" }
        Move-Item -LiteralPath "$Name.part" -Destination $Name
    }
    if ((Get-FileHash $Name).Hash -ne $Hash) { throw "Unexpected hash for $Name" }
}
Push-Location $deps
try {
    $nuget = Get-Command nuget.exe -ErrorAction SilentlyContinue
    if ($nuget) { $nuget = $nuget.Source }
    else {
        $nuget = "$deps/nuget.exe"
        if (!(Test-Path $nuget)) { Invoke-WebRequest https://dist.nuget.org/win-x86-commandline/latest/nuget.exe -OutFile $nuget }
        $signature = Get-AuthenticodeSignature $nuget
        if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'O=Microsoft Corporation,') {
            throw 'Expected a Microsoft-signed NuGet CLI.'
        }
    }
    Invoke-ProbeTool $nuget restore "$root/launcher/packages.config" -PackagesDirectory "$deps/packages" -NonInteractive
    Get-LauncherSource nlohmann.hpp https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp AAF127C04CB31C406E5B04A63F1AE89369FCCDE6D8FA7CDDA1ED4F32DFC5DE63
    Get-LauncherSource miniz.zip https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip ADA38DB0B703A56D3DD6D57BF84A9C5D664921D870D8FEA4DB153979FB5332C5
    Invoke-ProbeTool tar.exe -xf miniz.zip miniz.c miniz.h LICENSE
    $numbers = ($Version.Major,$Version.Minor,[Math]::Max($Version.Build,0),[Math]::Max($Version.Revision,0)) -join ','
    @"
#include <windows.h>
1 ICON "../LauncherIcons/wsuap-logo.ico"
1 VERSIONINFO
FILEVERSION $numbers
PRODUCTVERSION $numbers
FILETYPE VFT_APP
BEGIN
 BLOCK "StringFileInfo"
 BEGIN
  BLOCK "040904b0"
  BEGIN
   VALUE "FileDescription", "WSUAP Launcher"
   VALUE "ProductName", "WSUAP"
   VALUE "ProductVersion", "$Version"
   VALUE "FileVersion", "$Version"
  END
 END
 BLOCK "VarFileInfo"
 BEGIN
  VALUE "Translation", 0x409, 1200
 END
END
"@ | Set-Content Launcher.rc -Encoding ascii
    Invoke-ProbeTool msbuild.exe "$root/launcher/WSUAP.Launcher.vcxproj" /p:Platform=x64 /p:Configuration=Release /v:minimal
    $bin = "$root/build/LauncherNative/bin"
    $stage = [IO.Directory]::CreateDirectory("$root/build/Launcher-stage-$([guid]::NewGuid().ToString('N'))").FullName
    Get-ChildItem -LiteralPath $bin -Exclude *.lib,*.exp,*.pdb,*.winmd,*.ilk | Copy-Item -Destination $stage -Recurse
    [void][IO.Directory]::CreateDirectory("$stage/Assets")
    Copy-Item "$root/docs/images/wsuap-logo*.png","$root/build/LauncherIcons/*.ico","$PSScriptRoot/Workspace.svg" "$stage/Assets"
    Copy-Item "$root/launcher/capabilities.py","$root/launcher/update.ps1","$PSScriptRoot/*-LICENSE.txt" $stage
    Copy-Item LICENSE "$stage/miniz-LICENSE.txt"
    $crt = Get-ChildItem "$env:VCToolsRedistDir/x64/Microsoft.VC*.CRT" -Directory | Select-Object -First 1
    if (!$crt) { throw 'Missing Visual C++ runtime' }
    Copy-Item "$($crt.FullName)/*.dll" $stage -Force
    foreach ($name in 'WSUAP.Launcher.exe','WSUAP.Launcher.pri','App.xbf','Microsoft.UI.Xaml.dll','Assets/Workspace.svg') {
        if (!(Test-Path "$stage/$name")) { throw "Missing launcher file $name" }
    }
    $output = "$root/build/Launcher"
    $previous = "$root/build/LauncherNative/previous-$([guid]::NewGuid().ToString('N'))"
    if (Test-Path $output) { [IO.Directory]::Move($output,$previous) }
    try { [IO.Directory]::Move($stage,$output) }
    catch {
        if (Test-Path $previous) { [IO.Directory]::Move($previous,$output) }
        throw
    }
    Write-Output "$output/WSUAP.Launcher.exe"
} finally { Pop-Location }
