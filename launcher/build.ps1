#requires -Version 7.3
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/icons.ps1"
$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild/Current/Bin/MSBuild.exe' | Select-Object -First 1
if (!$msbuild) { throw '请安装 Visual Studio Build Tools 和 Windows 应用开发工具。' }
& $msbuild "$PSScriptRoot/WSUAP.Launcher.csproj" -restore -p:Configuration=Release -p:Platform=x64 -verbosity:minimal
if ($LASTEXITCODE) { throw 'WinUI 3 启动器构建失败。' }
